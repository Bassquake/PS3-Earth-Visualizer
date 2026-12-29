// What is playing, drawn over the Earth like the music player of the PS3 does: state, repeat and shuffle, cover, title,
// artist and album on the left; number, time, format and progress on the right.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct Track
{
    bool playing = false, paused = false, shuffle = false;
    enum { NoRepeat, RepeatAll, RepeatOne } repeat = NoRepeat;
    std::string title, details, format;                       // UTF-8; details is artist / album
    size_t number = 0, count = 0;                             // in the playlist; 0 if it is not in one
    double position = 0, length = 0;                          // seconds; length is 0 if it has no end
    std::shared_ptr<const std::vector<std::uint8_t>> cover;   // a picture file, or none
};

// The two halves of the display. Left: icons, cover and title. Right: number, time and format.
enum class Hide { Nothing, Right, Left, Both };

// Draws with Direct2D, on the thread that made it. That thread must have started COM.
class TrackPicture
{
public:
    explicit TrackPicture(const std::string& font);   // a font file; if it is not there, a font of Windows is used
    ~TrackPicture();

    // Draws a strip as wide as the picture of w by h, for its bottom. Returns whether the strip changed.
    bool draw(const Track& track, Hide hide, int w, int h);

    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;                 // RGBA, not premultiplied

private:
    struct Parts;
    std::unique_ptr<Parts> parts;
};
