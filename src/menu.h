// The menu of the right mouse button. Windows shows one of its own; elsewhere it is drawn over the picture.

#pragma once

#include <functional>
#include <string>
#include <vector>

struct MenuItem
{
    int id = 0;            // 0 is a line between items
    std::string text, key;
    bool on = false, enabled = true;
};

// Windows' menu, at a place in the window in pixels. Returns the id of what was chosen, or 0. It only returns once the menu
// is closed, so it calls frame meanwhile to keep the picture moving. window is an HWND.
int showWindowsMenu(void* window, const std::vector<MenuItem>& items, int x, int y, const std::function<void()>& frame);