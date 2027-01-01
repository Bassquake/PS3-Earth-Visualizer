// Draws the Earth for Kodi, on a thread of its own so that Kodi never waits for it.
//
// Kodi draws with Direct3D 11 and the Earth is drawn with Vulkan, so every picture goes through ordinary memory. One picture
// is drawn ahead, each time Kodi has taken the one before.

#pragma once

#include <memory>
#include <string>
#include <vector>

struct Settings
{
    std::string qrc;        // earth.qrc, for as long as the files from it are not there
    bool moon = false;
    bool random = false;    // the shots in a random order
    float stars = 2;
    int maxHeight = 1080;   // draw with at most this many lines, and let Kodi enlarge that
};

struct Picture
{
    int w = 0, h = 0;
    std::vector<unsigned char> pixels;   // RGBA, without gaps between the lines
};

// Where the show is, to go on from there later
struct Place
{
    bool flight = false;
    int shot = 0;
    float time = 0;
    unsigned shuffle = 0;   // the order of the shots, as in State
};

class Engine
{
public:
    enum class Show { Shots, Flight };

    // own is the folder of the add-on, with data/ and setup/. user gets what is made from earth.qrc, in its own data/.
    // UTF-8, with a slash at the end.
    Engine(const std::string& own, const std::string& user);
    ~Engine();   // waits until nothing is drawn any more

    void start(int w, int h, const Settings& settings);
    void stop();
    void set(const Settings& settings);
    void step(int shots);    // forward, or back if negative
    void nextTrack();        // the next shot, once this one has faded out
    void left(float seconds);   // until the track ends: the shot fades out just before that
    void show(Show what);
    Show showing() const;
    Place place() const;     // only while stopped, like go
    void go(const Place& to);

    // Swaps the newest picture into p and asks for the next. False if there is no new one yet.
    bool take(Picture& p);
    // What went wrong, once; otherwise empty.
    std::string problem();

private:
    struct Private;
    std::unique_ptr<Private> p;
};
