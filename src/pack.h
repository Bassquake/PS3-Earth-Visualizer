// One file with everything that was made from earth.qrc, to carry it from a PC to a device that cannot make it itself.
//
// "PS3EARTH", then little-endian 32-bit numbers: the version and the number of files. For each file the length of its
// name, its size, its name and its contents. A CRC-32 of all that comes last.

#pragma once

#include <SDL3/SDL.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pack
{
constexpr char Magic[] = "PS3EARTH";
constexpr Uint32 Version = 1;
constexpr size_t MaxSize = 128 * 1024 * 1024;
constexpr const char* LastFile = "camera/main.path";   // its presence means that everything is there

// Shaders that come with the program.
inline bool own(const std::string& name)
{
    for (const char* start : { "shaders/tone.", "shaders/exposure.", "shaders/ui.", "shaders/bright.", "shaders/merge.", "shaders/stars." }) if (name.rfind(start, 0) == 0) return true;
    return false;
}

// The files of the PS3, but not the ones that come with the program, or shaders for Direct3D.
inline bool wanted(const std::string& name)
{
    if (own(name)) return false;
    if (name.find("..") != std::string::npos || name.find('\\') != std::string::npos || name.find(':') != std::string::npos) return false;
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    const std::string folder = name.substr(0, name.find('/')), type = name.substr(dot);
    if (folder == "shaders") return type == ".spv" || type == ".layout";
    if (folder == "textures") return type == ".png" || type == ".dump";
    return folder == "camera" && type == ".path";
}

inline void number(std::string& to, Uint32 n)
{
    for (int i = 0; i < 4; i++) to += char(n >> (8 * i));
}

// data is the data folder, with a slash at the end.
inline void save(const std::string& data, const std::string& path)
{
    int count = 0;
    char** names = SDL_GlobDirectory(data.substr(0, data.size() - 1).c_str(), nullptr, 0, &count);
    if (!names) throw std::runtime_error("cannot list " + data + ": " + SDL_GetError());
    std::string files;
    Uint32 saved = 0;
    for (int i = 0; i < count; i++)
    {
        std::string name = names[i];
        for (char& c : name) if (c == '\\') c = '/';
        if (!wanted(name)) continue;
        size_t size = 0;
        void* bytes = SDL_LoadFile((data + name).c_str(), &size);
        if (!bytes) { SDL_free(names); throw std::runtime_error("cannot read " + data + name); }
        number(files, Uint32(name.size()));
        number(files, Uint32(size));
        files += name;
        files.append(static_cast<char*>(bytes), size);
        SDL_free(bytes);
        saved++;
    }
    SDL_free(names);
    std::string all = Magic;
    number(all, Version);
    number(all, saved);
    all += files;
    number(all, SDL_crc32(0, all.data(), all.size()));
    if (!SDL_SaveFile(path.c_str(), all.data(), all.size())) throw std::runtime_error("cannot save " + path + ": " + SDL_GetError());
}

// Unpacks such a file into data. The messages are short enough for the setup screen.
inline void unpack(const std::string& path, const std::string& data)
{
    SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
    if (!io) throw std::runtime_error("That file cannot be opened.");
    std::string all(8, '\0');
    const bool right = SDL_ReadIO(io, all.data(), 8) == 8 && all == Magic;   // before reading what may be a very large file
    std::vector<char> part(1 << 16);
    while (right && all.size() < MaxSize)
    {
        const size_t n = SDL_ReadIO(io, part.data(), part.size());
        if (n == 0) break;
        all.append(part.data(), n);
    }
    SDL_CloseIO(io);
    if (!right) throw std::runtime_error("That is not ps3-earth-android.dat.");

    auto number = [&](size_t at)
    {
        Uint32 n = 0;
        for (int i = 0; i < 4; i++) n |= Uint32(Uint8(all[at + i])) << (8 * i);
        return n;
    };
    const char* damaged = "That file is damaged. Copy it again.";
    if (all.size() < 20 || SDL_crc32(0, all.data(), all.size() - 4) != number(all.size() - 4)) throw std::runtime_error(damaged);
    if (number(8) != Version) throw std::runtime_error("That file is from another version.");

    const size_t end = all.size() - 4;
    std::vector<std::pair<std::string, std::pair<size_t, size_t>>> files;   // name, start and size
    size_t at = 16;
    bool complete = false;
    for (Uint32 i = number(12); i > 0; i--)
    {
        if (end - at < 8) throw std::runtime_error(damaged);
        const size_t length = number(at), size = number(at + 4);
        at += 8;
        if (length > end - at || size > end - at - length) throw std::runtime_error(damaged);
        const std::string name = all.substr(at, length);
        if (!wanted(name)) throw std::runtime_error(damaged);
        files.push_back({ name, { at + length, size } });
        complete |= name == LastFile;
        at += length + size;
    }
    if (!complete) throw std::runtime_error(damaged);
    for (bool last : { false, true })
        for (const auto& file : files)
        {
            if ((file.first == LastFile) != last) continue;
            const std::string target = data + file.first;
            SDL_CreateDirectory(target.substr(0, target.rfind('/')).c_str());
            if (!SDL_SaveFile(target.c_str(), all.data() + file.second.first, file.second.second)) throw std::runtime_error("Cannot save here: no space, or a read-only folder.");
        }
}
}
