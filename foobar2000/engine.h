// Draws the Earth in foobar2000's panels, on a thread of its own so that foobar2000 never waits for it.
//
// There is one Earth however many panels there are. It is in the newest panel that can be seen, so opening it in
// fullscreen takes it along, and closing that brings it back. All functions are for foobar2000's main thread.

#pragma once

#include <windows.h>

#include <string>

#include "track.h"

namespace engine
{
enum class Status { Starting, NeedsFiles, Preparing, Running, Failed };
// Path and Free: there, and back to what was on before. Sun: dragging moves the sun, or the view again.
// NewTrack: Next, but only while the show runs.
enum class Action { Restart, Next, Path, Free, Sun, Pause, NewTrack };

// Sent to a panel when something changed, so that it draws its text again.
constexpr UINT Changed = WM_APP + 1;

// own has shaders/ and setup/, which come with the component. data gets the files made from the user's earth.qrc.
// Both are UTF-8 with a slash at the end.
void configure(const std::string& own, const std::string& data);

void add(HWND panel);
void remove(HWND panel);    // returns once nothing draws in it any more
void prefer(HWND panel);    // show it in this one
void act(Action action);
void drag(float x, float y);  // in parts of the panel's height; only does something in Free
void zoom(float steps);       // of the mouse wheel; the same
void prepare(const std::string& qrc);   // earth.qrc, or a folder that has it
void setTrack(const Track& track);     // as it is now; its time goes on by itself until the next call
void setHidden(Hide hide);
void showMoon(bool show);
void setRandom(bool random);  // the order of the shots
void setFont(const std::string& file);  // copies the PS3's font for the track
void retry();               // after Failed
void quit();                // before foobar2000 unloads the component

struct Info
{
    Status status = Status::Starting;
    std::string text;       // the step while Preparing, or what went wrong
    bool path = false, paused = false, prepared = false;   // prepared: the files are there
    bool free = false, sun = false;   // sun: dragging moves it
    bool font = false;      // the PS3's font is there
    HWND shownIn = nullptr;
};
Info info();
}
