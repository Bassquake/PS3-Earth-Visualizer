// See menu.h. In a file of its own because windows.h defines names that main.cpp uses.

#include "menu.h"

#include <windows.h>

#include <exception>

namespace
{
const std::function<void()>* draw = nullptr;
std::exception_ptr problem;

void CALLBACK tick(HWND, UINT, UINT_PTR, DWORD)
{
    if (!draw || problem) return;
    try { (*draw)(); }
    catch (...) { problem = std::current_exception(); EndMenu(); }   // it must not pass through Windows' code
}

std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }   // the menu has only ASCII
}

int showWindowsMenu(void* window, const std::vector<MenuItem>& items, int x, int y, const std::function<void()>& frame)
{
    const HWND w = static_cast<HWND>(window);
    HMENU menu = CreatePopupMenu();
    for (const MenuItem& i : items)
    {
        if (!i.id) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); continue; }
        const std::wstring text = wide(i.key.empty() ? i.text : i.text + "\t" + i.key);
        AppendMenuW(menu, MF_STRING | (i.on ? MF_CHECKED : 0) | (i.enabled ? 0 : MF_GRAYED), UINT_PTR(i.id), text.c_str());
    }
    POINT at{ x, y };
    ClientToScreen(w, &at);
    draw = &frame;
    problem = nullptr;
    const UINT_PTR timer = SetTimer(nullptr, 0, USER_TIMER_MINIMUM, tick);
    const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, w, nullptr);
    KillTimer(nullptr, timer);
    draw = nullptr;
    DestroyMenu(menu);
    if (problem) std::rethrow_exception(problem);
    return chosen;
}