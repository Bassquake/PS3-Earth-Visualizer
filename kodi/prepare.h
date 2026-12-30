// Runs setup.ps1, which makes the files that the Earth needs from the user's own earth.qrc.
//
// Kodi often unloads the add-on between two tracks. The script goes on by itself then, and the add-on finds it again when it is
// loaded next: the script's output goes to a file, which nothing else can write to until the script has ended.

#pragma once

#include <string>

class Preparation
{
public:
    explicit Preparation(const std::string& output) : log(output) {}   // paths are UTF-8

    bool running() const;   // also if it was started before the add-on was loaded
    // Does nothing if it is running already. Throws if it cannot be started.
    void start(const std::string& script, const std::string& qrc, const std::string& data) const;
    std::string step() const;    // what it is doing, such as "2 of 5: converting the shaders"
    std::string error() const;   // why it failed

private:
    std::string log;
};
