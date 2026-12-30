// See clock.h.

#include "clock.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstdlib>

namespace
{
constexpr char Question[] = R"({"jsonrpc":"2.0","id":"ps3earth","method":"Player.GetProperties","params":{"playerid":0,"properties":["time","totaltime","speed"]}})";
constexpr char Mark[] = R"("id":"ps3earth")";

double number(const std::string& text, const char* name, size_t from)
{
    const size_t at = text.find(name, from);
    return at == std::string::npos ? 0 : std::atof(text.c_str() + at + std::char_traits<char>::length(name));
}

// Of {"hours":0,"milliseconds":0,"minutes":0,"seconds":0}
double seconds(const std::string& text, const char* name)
{
    const size_t at = text.find(name);
    if (at == std::string::npos) return 0;
    const std::string part = text.substr(at, text.find('}', at) - at);
    return number(part, "\"hours\":", 0) * 3600 + number(part, "\"minutes\":", 0) * 60 + number(part, "\"seconds\":", 0) + number(part, "\"milliseconds\":", 0) / 1000;
}

bool wait(SOCKET s, bool toWrite, int milliseconds)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    const timeval time{ 0, milliseconds * 1000 };
    return select(0, toWrite ? nullptr : &set, toWrite ? &set : nullptr, nullptr, &time) == 1;
}
}

void Clock::start()
{
    stop();
    quitting = known = false;
    thread = std::thread([this] { work(); });
}

void Clock::stop()
{
    quitting = true;
    if (thread.joinable()) thread.join();
}

float Clock::left() const
{
    std::lock_guard lock(mutex);
    const unsigned long long since = GetTickCount64() - when;
    if (!known || since > 3000) return Unknown;
    return float(remaining - (playing ? since / 1000.0 : 0));
}

// Kodi also sends news that nobody asked for, so this looks for the answer among everything received.
void Clock::read(std::string& received)
{
    const size_t at = received.find(Mark);
    if (at == std::string::npos) { if (received.size() > 100000) received.clear(); return; }
    const size_t error = received.find("\"error\"", at), total = received.find("\"totaltime\":", at);
    if (total == std::string::npos || received.find('}', total) == std::string::npos)
    {
        if (error == std::string::npos) return;   // the rest is still to come
        std::lock_guard lock(mutex);
        known = false;                            // nothing is on
        received.clear();
        return;
    }
    const std::string answer = received.substr(at);
    received.clear();
    const double length = seconds(answer, "\"totaltime\":");
    std::lock_guard lock(mutex);
    known = length > 0;   // radio has none
    remaining = length - seconds(answer, "\"time\":");
    playing = number(answer, "\"speed\":", 0) != 0;
    when = GetTickCount64();
}

// Never waits long, because Kodi waits for this when it stops the add-on.
void Clock::work()
{
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
    SOCKET s = INVALID_SOCKET;
    std::string received;
    unsigned long long next = 0;
    while (!quitting)
    {
        if (GetTickCount64() >= next)
        {
            if (s == INVALID_SOCKET)
            {
                next = GetTickCount64() + 5000;   // not again too soon if it fails
                s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                if (s == INVALID_SOCKET) continue;
                u_long on = 1;
                ioctlsocket(s, FIONBIO, &on);
                sockaddr_in to{};
                to.sin_family = AF_INET;
                to.sin_port = htons(9090);
                to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to);
                if (!wait(s, true, 100)) { closesocket(s); s = INVALID_SOCKET; continue; }
                received.clear();
            }
            next = GetTickCount64() + 500;
            if (send(s, Question, sizeof Question - 1, 0) != sizeof Question - 1) { closesocket(s); s = INVALID_SOCKET; next += 4500; continue; }
        }
        if (s == INVALID_SOCKET) { Sleep(50); continue; }
        if (!wait(s, false, 50)) continue;
        char part[4096];
        const int n = recv(s, part, sizeof part, 0);
        if (n <= 0) { closesocket(s); s = INVALID_SOCKET; next = GetTickCount64() + 5000; continue; }
        received.append(part, n);
        read(received);
    }
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
}
