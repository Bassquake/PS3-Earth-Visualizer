// See prepare.h.

#include "prepare.h"

#include <windows.h>

#include <cwchar>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace
{
std::wstring wide(const std::string& text)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), w.data(), n);
    return w;
}

std::wstring path(const std::string& text)
{
    std::wstring w = wide(text);
    for (wchar_t& c : w) if (c == L'/') c = L'\\';
    return w;
}

// This program's environment, without the modules of a newer PowerShell, which the one of Windows cannot use
std::vector<wchar_t> environment()
{
    std::vector<wchar_t> block;
    wchar_t* const all = GetEnvironmentStringsW();
    for (const wchar_t* e = all; e && *e; e += std::wcslen(e) + 1)
        if (_wcsnicmp(e, L"PSModulePath=", 13) != 0) block.insert(block.end(), e, e + std::wcslen(e) + 1);
    if (all) FreeEnvironmentStringsW(all);
    block.push_back(L'\0');
    return block;
}

// The rest of the last line that starts with name, or the last line of all if there is no name
std::string last(const std::string& log, const std::string& name)
{
    std::ifstream in(path(log), std::ios::binary);   // this lets others write to it
    std::string line, found;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.rfind(name, 0) == 0) found = line.substr(name.size());
    }
    return found;
}
}

bool Preparation::running() const
{
    const HANDLE file = CreateFileW(path(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(file);
    return false;
}

void Preparation::start(const std::string& script, const std::string& qrc, const std::string& data) const
{
    SECURITY_ATTRIBUTES inherit{ sizeof inherit, nullptr, TRUE };
    HANDLE handles[2];   // the script keeps the first one open for as long as it runs
    handles[0] = CreateFileW(path(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handles[0] == INVALID_HANDLE_VALUE)
    {
        if (GetLastError() == ERROR_SHARING_VIOLATION) return;
        throw std::runtime_error("Kodi's folder for the files of add-ons cannot be written to.");
    }
    handles[1] = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

    // Only these two, and none of what Kodi has open
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> memory(size);
    STARTUPINFOEXW s{};
    s.StartupInfo.cb = sizeof s;
    s.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    s.StartupInfo.hStdInput = handles[1];
    s.StartupInfo.hStdOutput = s.StartupInfo.hStdError = handles[0];
    s.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());

    wchar_t system[MAX_PATH];
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring shell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring command = L"\"" + shell + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" + path(script) +
                           L"\" -Qrc \"" + path(qrc) + L"\" -Data \"" + path(data) + L"\"";
    std::vector<wchar_t> variables = environment();
    PROCESS_INFORMATION p{};
    bool started = false;
    if (InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &size))
    {
        started = UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr) &&
                  CreateProcessW(shell.c_str(), command.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, variables.data(), nullptr, &s.StartupInfo, &p);
        DeleteProcThreadAttributeList(s.lpAttributeList);
    }
    CloseHandle(handles[0]);
    CloseHandle(handles[1]);
    if (!started) throw std::runtime_error("PowerShell could not be started to prepare the files.");
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
}

std::string Preparation::step() const { return last(log, "STEP "); }

std::string Preparation::error() const
{
    std::string text = last(log, "ERROR ");
    if (text.empty()) text = last(log, "");
    if (text.empty() || text.rfind("STEP ", 0) == 0) text = "It stopped before it was done.";
    return text;
}
