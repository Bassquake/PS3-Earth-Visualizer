// Test program: draws the globe with the converted PS3 shaders CubeEarthLayer (surface, clouds, specular),
// atm (atmosphere halo), TiledStars, Sun, Moon and the bloom shaders in glutils, used unmodified, through SDL's GPU API
// (Vulkan, Direct3D 12 or Metal).
//
// The PS3 computed some shader inputs at runtime, so they are not in earth.qrc and are recreated here:
//   - in-scattering and extinction lookups (single Rayleigh scattering, using ATM.mnu and the two tables that
//     are in earth.qrc: optical depth towards the sun, and sunlight on the ground)
//   - the specular power table (EARTH.mnu)
//   - the moon's surface, drawn from the places and sizes of its seas, and its orbit
//   - the exposure tables, filled as pass-throughs so that tone mapping can happen in a pass of its own (HDR.mnu)
//
// World space: Earth has radius 1, +z is north, +x is longitude 0, +y is 90 degrees east.

#include <SDL3/SDL.h>
#ifndef EARTH_PANEL   // the foobar2000 component includes this file and has no main; see foobar2000/engine.cpp
#include <SDL3/SDL_main.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <jni.h>
#include <sys/system_properties.h>
#endif

#ifdef EARTH_VR
#include <vulkan/vulkan_core.h>
#include <openxr/openxr.h>
#include <SDL3/SDL_openxr.h>
#endif

#include "pack.h"
#ifdef EARTH_METAL
#include "metal.h"
#endif

// ---- maths ----

constexpr float Pi = 3.14159265f;

struct Vec3 { float x, y, z; };
Vec3 operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Vec3 operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
Vec3 operator*(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
Vec3 operator*(Vec3 a, Vec3 b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 a) { return std::sqrt(dot(a, a)); }
Vec3 normalize(Vec3 a) { return a * (1.0f / length(a)); }
Vec3 cross(Vec3 a, Vec3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
Vec3 exp(Vec3 a) { return { std::exp(a.x), std::exp(a.y), std::exp(a.z) }; }
Vec3 fromLonLat(float lonDeg, float latDeg)
{
    float lon = lonDeg * Pi / 180, lat = latDeg * Pi / 180;
    return { std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat) };
}

using Mat4 = std::array<std::array<float, 4>, 4>;   // rows, as the Cg shaders expect

Mat4 multiply(const Mat4& a, const Mat4& b)
{
    Mat4 r{};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            for (int k = 0; k < 4; k++) r[i][j] += a[i][k] * b[k][j];
    return r;
}

Mat4 lookAt(Vec3 eye, Vec3 center, Vec3 up)
{
    Vec3 f = normalize(center - eye), s = normalize(cross(f, up)), u = cross(s, f);
    return { { { s.x, s.y, s.z, -dot(s, eye) }, { u.x, u.y, u.z, -dot(u, eye) }, { -f.x, -f.y, -f.z, dot(f, eye) }, { 0, 0, 0, 1 } } };
}

// Depth runs from 0 to 1, as in Vulkan and Direct3D.
Mat4 perspective(float fovyDeg, float aspect, float zn, float zf)
{
    float t = 1 / std::tan(fovyDeg * Pi / 360);
    return { { { t / aspect, 0, 0, 0 }, { 0, t, 0, 0 }, { 0, 0, zf / (zn - zf), zf * zn / (zn - zf) }, { 0, 0, -1, 0 } } };
}

// ---- atmosphere lookups ----

namespace atmosphere
{
constexpr float Top = 1.019f;                    // SHELL EPSILON
constexpr float H0 = 14.78f;                     // density = exp(-H0 * height fraction), about an 8 km scale height
const Vec3 SunColour = { 1.204f, 1.0f, 1.0f };   // SUN R/G/B
constexpr float SunIntensity = 16.0f;
constexpr float HorizonBleed = 0.14f;             // HORIZ BLEED
constexpr float BlurBoost = 0.75f;                // BLUR BOOST

// Reads a table saved by the PS3 program: big-endian floats, then its dimensions as integers.
std::vector<float> readDump(const std::string& bytes, size_t values, std::initializer_list<Uint32> dimensions)
{
    if (bytes.size() != (values + dimensions.size()) * 4) throw std::runtime_error("atmosphere table has the wrong size");
    std::vector<Uint32> raw(bytes.size() / 4);
    std::memcpy(raw.data(), bytes.data(), bytes.size());
    for (Uint32& x : raw) x = SDL_Swap32BE(x);
    if (!std::equal(dimensions.begin(), dimensions.end(), raw.begin() + values)) throw std::runtime_error("unexpected atmosphere table layout");
    std::vector<float> r(values);
    std::memcpy(r.data(), raw.data(), values * 4);
    return r;
}

Vec3 scattering{};   // per Earth radius at sea level; set from Sony's table by SunDepth::load
Vec3 beta() { return scattering; }
float density(float r) { return std::exp(-H0 * std::max(0.0f, (r - 1) / (Top - 1))); }

// Distance along the ray to a sphere around the origin; exit selects the exit point. Negative when missed.
float hit(Vec3 o, Vec3 d, float radius, bool exit)
{
    float b = dot(o, d), c = dot(o, o) - radius * radius, q = b * b - c;
    if (q < 0) return -1;
    return exit ? -b + std::sqrt(q) : -b - std::sqrt(q);
}

float opticalDepth(Vec3 a, Vec3 b, int steps)
{
    float sum = 0;
    for (int i = 0; i < steps; i++) sum += density(length(a + (b - a) * ((i + 0.5f) / steps)));
    return sum * length(b - a) / steps;
}

// Optical depth from a point in the atmosphere to the sun, from _optical_depth_table.dump.
struct SunDepth
{
    // The dump has a row per height and a column per cosine of the sun's angle from the vertical. The heights and
    // the lowest cosine are not stored: the heights follow from the last column (sun overhead), and the cosine was
    // found by fitting. Rows above LastRow are too noisy to use.
    static constexpr int Columns = 256, Rows = 39, Capacity = 40, LastRow = 34;
    static constexpr float LowestCosine = -0.13f;
    static constexpr int Heights = 48, Angles = Columns;
    std::vector<float> table = std::vector<float>(Heights * Angles);   // resampled to even heights, in units of beta

    void load(const std::string& bytes)
    {
        std::vector<float> dump = readDump(bytes, Capacity * Columns * 4, { Columns * Rows, Columns, Rows });
        auto red = [&](int row, int column) { return dump[(row * Columns + column) * 4]; };

        // Straight up from the ground, the density adds up to this distance.
        const float whole = (Top - 1) / H0, tail = std::exp(-H0);
        float r = red(0, Columns - 1) / whole;
        const float* colour = &dump[(20 * Columns + 128) * 4];
        scattering = { r, r * colour[1] / colour[0], r * colour[2] / colour[0] };

        float height[LastRow + 1];
        for (int i = 0; i <= LastRow; i++) height[i] = -std::log(red(i, Columns - 1) / (r * whole) + tail) / H0;
        for (int h = 0; h < Heights; h++)
        {
            float want = float(h) / (Heights - 1);
            int i = 0;
            while (i < LastRow - 1 && height[i + 1] < want) i++;
            float t = std::clamp((want - height[i]) / (height[i + 1] - height[i]), 0.0f, 1.0f);
            float above = std::exp(-H0 * std::max(0.0f, want - height[LastRow]));
            for (int a = 0; a < Angles; a++)
                table[h * Angles + a] = std::exp(std::log(red(i, a)) * (1 - t) + std::log(red(i + 1, a)) * t) / r * above;
        }
    }
    // From a height, from 0 at the ground to 1 at the top, and the cosine of the sun's angle from the vertical
    float at(float height, float mu) const
    {
        float y = std::clamp(height, 0.0f, 1.0f) * (Heights - 1), x = std::clamp((mu - LowestCosine) / (1 - LowestCosine), 0.0f, 1.0f) * (Angles - 1);
        int y0 = std::min(int(y), Heights - 2), x0 = std::min(int(x), Angles - 2);
        float fy = y - y0, fx = x - x0;
        const float* row = &table[y0 * Angles + x0];
        return (row[0] * (1 - fx) + row[1] * fx) * (1 - fy) + (row[Angles] * (1 - fx) + row[Angles + 1] * fx) * fy;
    }
};

// Sunlight on level ground against the cosine of the sun's angle, from _ie_table.dump. It is negative at night.
struct GroundLight
{
    static constexpr int Size = 256;
    static constexpr float LowestCosine = -0.5f;
    std::vector<float> dump;
    // The surface shader works out the light as offset - slope * a, with one value a per point.
    Vec3 offset{}, slope{};

    void load(const std::string& bytes)
    {
        dump = readDump(bytes, Size * 4, { Size });
        // Green gives a exactly; red and blue are straight lines fitted to the daytime part, with dim light counting more.
        float result[3][2];
        for (int c = 0; c < 3; c++)
        {
            double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int i = 0; i < Size; i++)
            {
                double x = 1 - dump[i * 4 + 1] / SunIntensity, y = dump[i * 4 + c];
                if (x >= 1) continue;
                double w = 1 / std::max(y, 0.5);   // keeps the colour right near sunset
                n += w; sx += w * x; sy += w * y; sxx += w * x * x; sxy += w * x * y;
            }
            double k = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            result[c][0] = float((sy - k * sx) / n);
            result[c][1] = float(-k);
        }
        offset = { result[0][0], result[1][0], result[2][0] };
        slope = { result[0][1], result[1][1], result[2][1] };
    }

    float encode(float cosine) const
    {
        float x = std::clamp((cosine - LowestCosine) / (1 - LowestCosine), 0.0f, 1.0f) * (Size - 1);
        int i = std::min(int(x), Size - 2);
        auto at = [&](int c) { return dump[i * 4 + c] + (dump[i * 4 + 4 + c] - dump[i * 4 + c]) * (x - i); };
        // At night red is the most negative, so using it there keeps every colour below zero.
        return 1 - std::min(at(1), at(1) > 0 ? at(1) : at(0) / SunColour.x) / SunIntensity;
    }
};

// e to the power of -x, for x from 0. As good as std::exp for a float, but compilers can do several at a time.
inline float fade(float x)
{
    x = std::min(x, 80.0f);
    const int n = int(x * 1.44269504f + 0.5f);
    const float f = n * 0.693147181f - x;
    const float e = 1 + f * (1 + f * (0.5f + f * (1 / 6.0f + f * (1 / 24.0f + f * (1 / 120.0f + f * (1 / 720.0f))))));
    const Uint32 bits = Uint32(127 - n) << 23;
    float power;
    std::memcpy(&power, &bits, 4);
    return e * power;
}

// Light scattered towards the eye along each segment from a (near) to b (far). Dust that scatters all colours alike, and
// nearly straight on, is not in Sony's files. It is matched to a video of shot 1 on a PS3, where the sun is behind Earth.
template <int N> void inScatter(const SunDepth& sunDepth, const Vec3 (&a)[N], const Vec3 (&b)[N], Vec3 sun, Vec3 (&light)[N])
{
    // The loops over i are kept simple, so that compilers can do several rays at a time.
    const int Steps = 16;
    const Vec3 beta = atmosphere::beta();
    float ax[N], ay[N], az[N], dx[N], dy[N], dz[N], step[N], depth[N] = {}, red[N] = {}, green[N] = {}, blue[N] = {};
    float height[N], mu[N], sunward[N], rho[N];
    for (int i = 0; i < N; i++)
    {
        const Vec3 d = (b[i] - a[i]) * (1.0f / Steps);
        ax[i] = a[i].x; ay[i] = a[i].y; az[i] = a[i].z;
        dx[i] = d.x; dy[i] = d.y; dz[i] = d.z;
        step[i] = length(d);
    }
    for (int s = 0; s < Steps; s++)
    {
        const float t = s + 0.5f;
        for (int i = 0; i < N; i++)
        {
            const float x = ax[i] + dx[i] * t, y = ay[i] + dy[i] * t, z = az[i] + dz[i] * t, r = std::sqrt(x * x + y * y + z * z);
            height[i] = (r - 1) * (1 / (Top - 1));
            mu[i] = (x * sun.x + y * sun.y + z * sun.z) / r;
            rho[i] = fade(H0 * std::max(0.0f, height[i])) * step[i];
        }
        for (int i = 0; i < N; i++) sunward[i] = sunDepth.at(height[i], mu[i]);
        for (int i = 0; i < N; i++)
        {
            // Red reaches 1 in Sony's table where Earth is in the way, which is a little below the horizon.
            const float visible = std::min(std::max((0.999f - sunward[i] * beta.x) * 50, 0.0f), 1.0f) * rho[i];
            const float whole = depth[i] + rho[i] * 0.5f + sunward[i];
            red[i] += fade(beta.x * whole) * visible;
            green[i] += fade(beta.y * whole) * visible;
            blue[i] += fade(beta.z * whole) * visible;
            depth[i] += rho[i];
        }
    }
    for (int i = 0; i < N; i++)
    {
        const float c = dot(normalize(b[i] - a[i]), sun), dust = 0.15f * beta.x * std::pow(std::max(c, 0.0f), 50.0f);
        light[i] = Vec3{ red[i], green[i], blue[i] } * (beta + Vec3{ dust, dust, dust }) * SunColour * (SunIntensity * 3 / (16 * Pi) * (1 + c * c));
    }
}
}

// ---- SDL GPU helpers ----

std::string root;
std::string ownRoot;   // where the files are that come with the program, if they are not in root too

// Where a file of the data folder is. In an Android app the ones that come with the program stay inside the app.
std::string place(const std::string& name)
{
#ifdef SDL_PLATFORM_ANDROID
    if (pack::own(name)) return name;
#endif
    if (!ownRoot.empty() && pack::own(name)) return ownRoot + name;
    return root + name;
}

const char* const AppName = "PS3 Earth Visualizer v" EARTH_VERSION;   // the version is set in CMakeLists.txt

template <typename T> T* check(T* p)
{
    if (!p) throw std::runtime_error(SDL_GetError());
    return p;
}
void check(bool ok)
{
    if (!ok) throw std::runtime_error(SDL_GetError());
}

std::string readFile(const std::string& path)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) throw std::runtime_error("cannot read " + path);
    std::string s(static_cast<char*>(data), size);
    SDL_free(data);
    return s;
}

// Loads a PNG as RGBA; the caller frees it.
SDL_Surface* loadSurface(const std::string& path)
{
    SDL_Surface* raw = SDL_LoadPNG(path.c_str());
    if (!raw) throw std::runtime_error("cannot load " + path + " (run prepare_textures.ps1 first): " + SDL_GetError());
    SDL_Surface* s = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(raw);
    return check(s);
}

// 16-bit floats are used because every GPU can filter them, which is not so for 32-bit ones.
Uint16 toHalf(float f)
{
    Uint32 x;
    std::memcpy(&x, &f, 4);
    Uint32 sign = (x >> 16) & 0x8000;
    x &= 0x7fffffff;
    if (x >= 0x477ff000) return Uint16(sign | 0x7bff);                                  // clamp to the largest value
    if (x < 0x38800000) return Uint16(sign | Uint32(std::lrint(std::fabs(f) * 16777216.0f)));   // denormal
    return Uint16(sign | ((x - 0x38000000 + 0x0fff + ((x >> 13) & 1)) >> 13));
}

float fromHalf(Uint16 h)
{
    int exponent = (h >> 10) & 31, fraction = h & 1023;
    float f = exponent ? std::ldexp(float(fraction + 1024), exponent - 25) : std::ldexp(float(fraction), -24);
    return h & 0x8000 ? -f : f;
}

std::vector<Uint16> toHalf(const std::vector<float>& v)
{
    std::vector<Uint16> r(v.size());
    std::transform(v.begin(), v.end(), r.begin(), [](float f) { return toHalf(f); });
    return r;
}

// Uniform values laid out as described by the .layout file next to the shader: one vec4 per slot.
struct UniformBlock
{
    std::map<std::string, std::pair<int, int>> members;   // name -> first slot, slot count
    std::vector<unsigned char> data;

    void set(const char* member, const float* values, int count)
    {
        auto m = members.find(member);
        if (m == members.end()) throw std::runtime_error(std::string("no uniform ") + member);
        if (count > m->second.second * 4) throw std::runtime_error(std::string("too many values for ") + member);
        std::memcpy(data.data() + m->second.first * 16, values, count * sizeof(float));
    }
    void set(const char* member, std::initializer_list<float> v) { set(member, v.begin(), int(v.size())); }
    void set(const char* member, Vec3 v) { set(member, { v.x, v.y, v.z }); }
    void set(const char* member, const Mat4& m) { set(member, m[0].data(), 16); }
};

// DXC says of every texture that it may or may not hold depth values. Early Vulkan drivers for Arm's Mali graphics chips, such
// as the Galaxy S7's, then refuse the whole shader. None of the textures here hold depth, so say that instead.
void declareNoDepth(std::string& spirv)
{
    std::vector<Uint32> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), words.size() * 4);
    for (size_t i = 5; i < words.size();)   // after the header
    {
        const Uint32 length = words[i] >> 16, instruction = words[i] & 0xffff;
        if (length == 0 || length > words.size() - i) return;
        if (instruction == 25 && length > 4 && words[i + 4] == 2) words[i + 4] = 0;   // OpTypeImage: 0 is no depth, 2 is unknown
        i += length;
    }
    std::memcpy(&spirv[0], words.data(), words.size() * 4);
}

struct Shader
{
    SDL_GPUShader* handle = nullptr;
    UniformBlock uniforms;
    std::map<std::string, int> samplers;
};

struct Gpu
{
    SDL_GPUDevice* device = nullptr;
#ifdef EARTH_VR
    XrInstance xr = XR_NULL_HANDLE;
    XrSystemId xrSystem = XR_NULL_SYSTEM_ID;
    std::vector<const char*> xrExtensions;   // set these before init
#endif
    std::vector<SDL_GPUTexture*> textures;
    std::vector<SDL_GPUSampler*> samplers;
    std::vector<SDL_GPUBuffer*> buffers;
    std::vector<SDL_GPUTransferBuffer*> transfers;
    std::vector<SDL_GPUGraphicsPipeline*> pipelines;

    void init(const std::string& driver, bool debug)
    {
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
#ifdef EARTH_METAL
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
#endif
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
        // These are not needed here, and asking for them would rule out some mobile and Arm GPUs.
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
#ifdef SDL_PLATFORM_ANDROID
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
#endif
#ifdef EARTH_VR
        SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_XR_ENABLE_BOOLEAN, true);
        SDL_SetPointerProperty(p, SDL_PROP_GPU_DEVICE_CREATE_XR_INSTANCE_POINTER, &xr);
        SDL_SetPointerProperty(p, SDL_PROP_GPU_DEVICE_CREATE_XR_SYSTEM_ID_POINTER, &xrSystem);
        SDL_SetNumberProperty(p, SDL_PROP_GPU_DEVICE_CREATE_XR_EXTENSION_COUNT_NUMBER, Sint64(xrExtensions.size()));
        SDL_SetPointerProperty(p, SDL_PROP_GPU_DEVICE_CREATE_XR_EXTENSION_NAMES_POINTER, xrExtensions.data());
#endif
        if (!driver.empty()) SDL_SetStringProperty(p, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver.c_str());
        device = SDL_CreateGPUDeviceWithProperties(p);
        SDL_DestroyProperties(p);
        check(device);
    }

    ~Gpu()
    {
        if (!device) return;
        SDL_WaitForGPUIdle(device);
        for (auto* x : pipelines) SDL_ReleaseGPUGraphicsPipeline(device, x);
        for (auto* x : transfers) SDL_ReleaseGPUTransferBuffer(device, x);
        for (auto* x : buffers) SDL_ReleaseGPUBuffer(device, x);
        for (auto* x : samplers) SDL_ReleaseGPUSampler(device, x);
        for (auto* x : textures) SDL_ReleaseGPUTexture(device, x);
        SDL_DestroyGPUDevice(device);
    }

    // The caller owns the result unless it is added to textures.
    SDL_GPUTexture* createTexture(int w, int h, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, int levels = 1)
    {
        SDL_GPUTextureCreateInfo i{};
        i.type = SDL_GPU_TEXTURETYPE_2D;
        i.format = format;
        i.usage = usage;
        i.width = w; i.height = h;
        i.layer_count_or_depth = 1;
        i.num_levels = levels;
        return check(SDL_CreateGPUTexture(device, &i));
    }

    SDL_GPUSampler* createSampler(SDL_GPUFilter filter, SDL_GPUSamplerAddressMode wrap, float anisotropy = 0)
    {
        SDL_GPUSamplerCreateInfo i{};
        i.min_filter = i.mag_filter = filter;
        i.mipmap_mode = anisotropy > 0 ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        i.address_mode_u = i.address_mode_v = i.address_mode_w = wrap;
        i.enable_anisotropy = anisotropy > 0;
        i.max_anisotropy = anisotropy;
        i.max_lod = 1000;
        samplers.push_back(check(SDL_CreateGPUSampler(device, &i)));
        return samplers.back();
    }

    SDL_GPUTransferBuffer* createTransfer(SDL_GPUTransferBufferUsage usage, Uint32 size)
    {
        SDL_GPUTransferBufferCreateInfo i{};
        i.usage = usage;
        i.size = size;
        return check(SDL_CreateGPUTransferBuffer(device, &i));
    }

    void fill(SDL_GPUTransferBuffer* transfer, const void* data, Uint32 size)
    {
        void* p = check(SDL_MapGPUTransferBuffer(device, transfer, true));
        std::memcpy(p, data, size);
        SDL_UnmapGPUTransferBuffer(device, transfer);
    }

    // Copies whole images; cycling keeps frames that are still being drawn intact.
    void copyToTexture(SDL_GPUCopyPass* pass, SDL_GPUTransferBuffer* transfer, SDL_GPUTexture* texture, int w, int h)
    {
        SDL_GPUTextureTransferInfo from{};
        from.transfer_buffer = transfer;
        SDL_GPUTextureRegion to{};
        to.texture = texture;
        to.w = w; to.h = h; to.d = 1;
        SDL_UploadToGPUTexture(pass, &from, &to, true);
    }

    // A texture that never changes.
    SDL_GPUTexture* loadTexture(int w, int h, SDL_GPUTextureFormat format, const void* pixels, Uint32 size, bool mipmaps = false)
    {
        int levels = 1;
        if (mipmaps) while ((std::max(w, h) >> levels) > 0) levels++;
        SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (mipmaps ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0);
        textures.push_back(createTexture(w, h, format, usage, levels));
        SDL_GPUTransferBuffer* transfer = createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
        fill(transfer, pixels, size);
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(device));
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        copyToTexture(pass, transfer, textures.back(), w, h);
        SDL_EndGPUCopyPass(pass);
        if (mipmaps) SDL_GenerateMipmapsForGPUTexture(cmd, textures.back());
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        check(SDL_SubmitGPUCommandBuffer(cmd));
        return textures.back();
    }

    SDL_GPUTexture* loadImage(const std::string& path, bool mipmaps = true)
    {
        SDL_Surface* s = loadSurface(path);
        SDL_GPUTexture* t = loadTexture(s->w, s->h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, s->pixels, s->w * s->h * 4, mipmaps);
        SDL_DestroySurface(s);
        return t;
    }

    SDL_GPUBuffer* loadBuffer(SDL_GPUBufferUsageFlags usage, const void* data, Uint32 size)
    {
        SDL_GPUBufferCreateInfo i{};
        i.usage = usage;
        i.size = size;
        buffers.push_back(check(SDL_CreateGPUBuffer(device, &i)));
        SDL_GPUTransferBuffer* transfer = createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
        fill(transfer, data, size);
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(device));
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation from{ transfer, 0 };
        SDL_GPUBufferRegion to{ buffers.back(), 0, size };
        SDL_UploadToGPUBuffer(pass, &from, &to, false);
        SDL_EndGPUCopyPass(pass);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        check(SDL_SubmitGPUCommandBuffer(cmd));
        return buffers.back();
    }

    // Reads name.spv or name.dxil, whichever the driver takes, and name.layout. For Metal it converts name.spv.
    Shader loadShader(const std::string& name, SDL_GPUShaderStage stage)
    {
        Shader s;
        std::istringstream layout(readFile(place(name + ".layout")));
        std::string kind;
        int slots = 0;
        while (layout >> kind)
        {
            std::string member;
            int slot = 0, count = 0;
            if (kind == "slots") layout >> slots;
            else if (kind == "sampler") { layout >> member >> slot; s.samplers[member] = slot; }
            else if (kind == "uniform") { layout >> member >> slot >> count; s.uniforms.members[member] = { slot, count }; }
            else layout >> member >> slot;   // vertex input, not needed here
            if (!layout) throw std::runtime_error("bad layout file for " + name);
        }
        s.uniforms.data.resize(slots * 16);

        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
        const bool spirv = formats & SDL_GPU_SHADERFORMAT_SPIRV;
        bool metal = false;
#ifdef EARTH_METAL
        metal = !spirv && (formats & SDL_GPU_SHADERFORMAT_MSL);
#endif
        std::string code = readFile(place(name + (spirv || metal ? ".spv" : ".dxil")));
        if (spirv || metal) declareNoDepth(code);
#ifdef EARTH_METAL
        if (metal)
        {
            try { code = toMetal(code, stage == SDL_GPU_SHADERSTAGE_VERTEX); }
            catch (const std::exception& e) { throw std::runtime_error(name + ": " + e.what()); }
        }
#endif
        SDL_GPUShaderCreateInfo i{};
        i.code = reinterpret_cast<const Uint8*>(code.data());
        i.code_size = code.size();
        i.entrypoint = metal ? "main0" : "main";
        i.format = spirv ? SDL_GPU_SHADERFORMAT_SPIRV : metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_DXIL;
        i.stage = stage;
        i.num_samplers = Uint32(s.samplers.size());
        i.num_uniform_buffers = slots > 0;
        s.handle = SDL_CreateGPUShader(device, &i);
        if (!s.handle) throw std::runtime_error(name + ": " + SDL_GetError());
        return s;
    }
};

// For --measure: how long each step of drawing takes. It waits for the GPU after every step, so it is off otherwise.
struct Stopwatch
{
    bool on = false;
    Uint64 last = 0;
    std::vector<std::pair<std::string, Uint64>> steps;

    // Ends a step. cmd becomes a new command buffer.
    void step(Gpu& gpu, SDL_GPUCommandBuffer*& cmd, const char* name)
    {
        if (!on) return;
        check(SDL_SubmitGPUCommandBuffer(cmd));
        check(SDL_WaitForGPUIdle(gpu.device));
        add(name);
        cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
    }

    void add(const char* name)
    {
        if (!on) return;
        const Uint64 now = SDL_GetTicksNS();
        auto s = std::find_if(steps.begin(), steps.end(), [&](const auto& x) { return x.first == name; });
        if (s == steps.end()) s = steps.insert(s, { name, 0 });
        s->second += now - last;
        last = now;
    }
} stopwatch;

struct PipelineOptions
{
    SDL_GPUTextureFormat colour, depth = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::vector<Uint32> attributes = {};   // locations of interleaved vec4 vertex attributes
    bool cull = false, blend = false, over = false,   // blend adds light, over covers with premultiplied alpha
         depthTest = true, depthWrite = false;
    bool writeAlpha = true;
    std::string vertexShader = {};    // if it does not share the fragment shader's name
};

struct Pipeline
{
    SDL_GPUGraphicsPipeline* handle = nullptr;
    UniformBlock vp, fp;
    std::map<std::string, int> samplers;
    std::vector<SDL_GPUTextureSamplerBinding> bindings;

    void init(Gpu& gpu, const std::string& name, const PipelineOptions& o)
    {
        Shader vs = gpu.loadShader((o.vertexShader.empty() ? name : o.vertexShader) + ".vert", SDL_GPU_SHADERSTAGE_VERTEX);
        Shader fs = gpu.loadShader(name + ".frag", SDL_GPU_SHADERSTAGE_FRAGMENT);
        vp = vs.uniforms; fp = fs.uniforms; samplers = fs.samplers;
        bindings.resize(samplers.size());

        SDL_GPUVertexBufferDescription buffer{};
        buffer.pitch = Uint32(o.attributes.size() * 16);
        std::vector<SDL_GPUVertexAttribute> attributes;
        for (Uint32 location : o.attributes)
            attributes.push_back({ location, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, Uint32(attributes.size() * 16) });

        SDL_GPUColorTargetDescription target{};
        target.format = o.colour;
        target.blend_state.enable_color_write_mask = !o.writeAlpha;
        target.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B;
        if (o.blend || o.over)
        {
            SDL_GPUColorTargetBlendState& b = target.blend_state;
            b.enable_blend = true;
            b.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            b.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            b.src_alpha_blendfactor = b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            b.color_blend_op = b.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            if (o.over) b.dst_color_blendfactor = b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        }

        SDL_GPUGraphicsPipelineCreateInfo i{};
        i.vertex_shader = vs.handle;
        i.fragment_shader = fs.handle;
        i.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        if (!attributes.empty())
        {
            i.vertex_input_state.vertex_buffer_descriptions = &buffer;
            i.vertex_input_state.num_vertex_buffers = 1;
            i.vertex_input_state.vertex_attributes = attributes.data();
            i.vertex_input_state.num_vertex_attributes = Uint32(attributes.size());
        }
        i.rasterizer_state.cull_mode = o.cull ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
        i.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        i.rasterizer_state.enable_depth_clip = true;
        i.target_info.color_target_descriptions = &target;
        i.target_info.num_color_targets = 1;
        if (o.depth != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            i.depth_stencil_state.enable_depth_test = o.depthTest;
            i.depth_stencil_state.enable_depth_write = o.depthWrite;
            i.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
            i.target_info.has_depth_stencil_target = true;
            i.target_info.depth_stencil_format = o.depth;
        }
        handle = SDL_CreateGPUGraphicsPipeline(gpu.device, &i);
        std::string error = handle ? "" : SDL_GetError();
        SDL_ReleaseGPUShader(gpu.device, vs.handle);
        SDL_ReleaseGPUShader(gpu.device, fs.handle);
        if (!handle) throw std::runtime_error(name + ": " + error);
        gpu.pipelines.push_back(handle);
    }

    void set(const char* sampler, SDL_GPUTexture* texture, SDL_GPUSampler* how)
    {
        auto s = samplers.find(sampler);
        if (s == samplers.end()) throw std::runtime_error(std::string("no sampler ") + sampler);
        bindings[s->second] = { texture, how };
    }

    // Sends the current uniforms and textures; call after changing them and before drawing.
    void apply(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) const
    {
        SDL_BindGPUGraphicsPipeline(pass, handle);
        if (!bindings.empty()) SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), Uint32(bindings.size()));
        if (!vp.data.empty()) SDL_PushGPUVertexUniformData(cmd, 0, vp.data.data(), Uint32(vp.data.size()));
        if (!fp.data.empty()) SDL_PushGPUFragmentUniformData(cmd, 0, fp.data.data(), Uint32(fp.data.size()));
    }
};

#include "touch.h"
#include "drawn_menu.h"

struct Mesh
{
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    Uint32 count = 0;

    void init(Gpu& gpu, const std::vector<float>& v, const std::vector<Uint32>& i)
    {
        vertices = gpu.loadBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, v.data(), Uint32(v.size() * sizeof(float)));
        indices = gpu.loadBuffer(SDL_GPU_BUFFERUSAGE_INDEX, i.data(), Uint32(i.size() * sizeof(Uint32)));
        count = Uint32(i.size());
    }

    void draw(SDL_GPURenderPass* pass) const { draw(pass, 0, count); }

    void draw(SDL_GPURenderPass* pass, Uint32 first, Uint32 count) const
    {
        SDL_GPUBufferBinding v{ vertices, 0 }, i{ indices, 0 };
        SDL_BindGPUVertexBuffers(pass, 0, &v, 1);
        SDL_BindGPUIndexBuffer(pass, &i, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, count, 1, first, 0, 0);
    }
};

// A small floating-point texture that is recalculated every frame.
struct Lookup
{
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTransferBuffer* transfer = nullptr;

    void update(Gpu& gpu, SDL_GPUCopyPass* pass, int w, int h, const std::vector<float>& values)
    {
        std::vector<Uint16> half = toHalf(values);
        Uint32 size = Uint32(half.size() * 2);
        if (!texture)
        {
            texture = gpu.createTexture(w, h, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTUREUSAGE_SAMPLER);
            gpu.textures.push_back(texture);
            transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
            gpu.transfers.push_back(transfer);
        }
        gpu.fill(transfer, half.data(), size);
        gpu.copyToTexture(pass, transfer, texture, w, h);
    }
};

// ---- brightness ----

// The settings that Sony's presets change. The values here are those of the main menus.
struct Look
{
    float whiteLevel = 3.40918f, glareLevel = 5.58999f, glareThreshold = 0.552855f, glarePower = 1.45048f;
    float glareSize = 8;                                   // the glow is made from a picture 2 to this power wide
    float glareRed = 2.54f, glareGreen = 2.67f, glareBlue = 2.9f;
    float minExposure = 0.4f, maxExposure = 1.16f;
    float groundBrightness = 0.0379999f, hazeSky = 2.176f;
    float landAlbedo = 0.036f, landPower = 20, seaAlbedo = 0.0580002f, seaPower = 10;
    float starsFactor = 0.000194f, starsPower = 2.1493f, starsWhiteness = 0.217f;
    float sunriseU = 10.4f, sunriseV = 0.2f, sunriseStart = -4, sunriseEnd = 3.5f;
    float cloudBrightness = 0.305f, cloudBlend = 0.352999f;
    // Clouds look raised by the parallax, and throw a shadow. Both have a value for near and one for far away.
    float cloudParallax = 0.149992f, cloudParallaxNear = 0.6f, cloudParallaxBias = 0;
    float cloudShadow = 0.81f, cloudShadowNear = 3.75f;

    // The names used by prepare_camera.ps1, which also tells where each comes from
    static const std::vector<std::pair<const char*, float Look::*>>& names()
    {
        static const std::vector<std::pair<const char*, float Look::*>> all = {
            { "white_level", &Look::whiteLevel }, { "glare_level", &Look::glareLevel }, { "glare_threshold", &Look::glareThreshold },
            { "glare_power", &Look::glarePower }, { "glare_size", &Look::glareSize }, { "glare_red", &Look::glareRed },
            { "glare_green", &Look::glareGreen }, { "glare_blue", &Look::glareBlue }, { "min_exposure", &Look::minExposure },
            { "max_exposure", &Look::maxExposure }, { "ground_brightness", &Look::groundBrightness }, { "haze_sky", &Look::hazeSky },
            { "land_albedo", &Look::landAlbedo }, { "land_power", &Look::landPower }, { "sea_albedo", &Look::seaAlbedo },
            { "sea_power", &Look::seaPower }, { "stars_factor", &Look::starsFactor }, { "stars_power", &Look::starsPower },
            { "stars_whiteness", &Look::starsWhiteness }, { "sunrise_u", &Look::sunriseU }, { "sunrise_v", &Look::sunriseV },
            { "sunrise_start", &Look::sunriseStart }, { "sunrise_end", &Look::sunriseEnd },
            { "cloud_brightness", &Look::cloudBrightness }, { "cloud_blend", &Look::cloudBlend },
            { "cloud_parallax", &Look::cloudParallax }, { "cloud_parallax_near", &Look::cloudParallaxNear },
            { "cloud_parallax_bias", &Look::cloudParallaxBias }, { "cloud_shadow", &Look::cloudShadow },
            { "cloud_shadow_near", &Look::cloudShadowNear } };
        return all;
    }

    void set(const std::string& name, float value)
    {
        for (auto& n : names()) if (name == n.first) { this->*n.second = value; return; }
        throw std::runtime_error("unknown look setting " + name);
    }

    bool operator==(const Look& other) const
    {
        for (auto& n : names()) if (this->*n.second != other.*n.second) return false;
        return true;
    }
};
// Automatic exposure with the settings in SimpleAutoExp.mnu. Sony's GlareSourcePre shader writes the brightness of
// the scene, with tone mapping undone, to alpha; a small copy of that picture is read back and averaged here.
// How the PS3 program turned that into an exposure is not known: key / average is the usual way. A cubic mean, in which
// bright areas count more, fits videos of shots 1a and 4b on a PS3 better than a plain one.
class AutoExposure
{
public:
    float value = 1.16f, average = 0;
    bool fixed = false;

    void init(Gpu& g) { gpu = &g; }

    // The next measurement takes effect at once instead of slowly.
    void jump() { settled = false; }

    void setLimits(float low, float high)
    {
        min = low; max = std::max(low, high);   // shots 6 and 6a have a maximum below the minimum, and look like the minimum in a video
        target = std::min(std::max(target, min), max);
        if (!fixed) value = std::min(std::max(value, min), max);
    }

    void resize(int w, int h)
    {
        release();
        width = w; height = h;
        transfer = gpu->createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, w * h * 8);
    }

    void release()
    {
        if (!gpu) return;
        SDL_ReleaseGPUFence(gpu->device, fence);
        SDL_ReleaseGPUTransferBuffer(gpu->device, transfer);
        fence = nullptr; transfer = nullptr;
        recorded = false;
    }

    void update(float seconds)
    {
        if (fence && SDL_QueryGPUFence(gpu->device, fence))
        {
            // It is finished, so this returns at once, but it makes SDL tidy up the commands it belongs to. SDL uses a released
            // fence again, and would otherwise take them for unfinished ones and keep more and more of them.
            check(SDL_WaitForGPUFences(gpu->device, true, &fence, 1));
            SDL_ReleaseGPUFence(gpu->device, fence);
            fence = nullptr;
            const Uint16* pixels = static_cast<const Uint16*>(check(SDL_MapGPUTransferBuffer(gpu->device, transfer, false)));
            double sum = 0;
            for (int i = 0; i < width * height; i++) sum += std::pow(std::max(fromHalf(pixels[i * 4 + 3]), 0.0f), 3.0f);
            SDL_UnmapGPUTransferBuffer(gpu->device, transfer);
            average = float(std::cbrt(sum / (width * height)));
            target = std::min(std::max(Key / std::max(average, 1e-4f), min), max);
            if (!settled && !fixed) value = target;
            settled = true;
        }
        // FILTER SPEED is a share per frame, at 60 frames a second.
        if (!fixed) value += (target - value) * (1 - std::pow(1 - Speed, seconds * 60));
    }

    // Asks for a copy of the small picture, unless one is still on its way.
    void measure(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* small, int x, int y)
    {
        if (fence || recorded) return;
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion from{};
        from.texture = small;
        from.x = x; from.y = y;
        from.w = width; from.h = height; from.d = 1;
        SDL_GPUTextureTransferInfo to{};
        to.transfer_buffer = transfer;
        SDL_DownloadFromGPUTexture(pass, &from, &to);
        SDL_EndGPUCopyPass(pass);
        recorded = true;
    }

    void submit(SDL_GPUCommandBuffer* cmd)
    {
        if (recorded) fence = check(SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
        else check(SDL_SubmitGPUCommandBuffer(cmd));
        recorded = false;
    }

private:
    // Key is matched to the same videos (KEY VALUE is 1, for an average that is not known). Only the brightest shots depend on it.
    static constexpr float Key = 0.76f, Speed = 0.01f;
    float min = 0.4f, max = 1.16f;
    Gpu* gpu = nullptr;
    SDL_GPUTransferBuffer* transfer = nullptr;
    SDL_GPUFence* fence = nullptr;
    int width = 0, height = 0;
    float target = 1.16f;
    bool recorded = false, settled = false;
};

// ---- bloom ----

// Glow around bright things, made with Sony's own shaders and HDR.mnu. The program that ran them is not in
// earth.qrc, so the order of the passes and the weight of each size are worked out from the shaders and presets.
// How strongly something glows is kept in the picture's alpha, in eighths: the sun writes 1, the atmosphere its
// sunrise term, and the surface what the exposure table gives for its brightness.
class Bloom
{
public:
    int smoothing = 0;   // of jagged edges: 0 for none, 1 or 2. Only where ownMerge is used.
    void init(Gpu& g, SDL_GPUTextureFormat targetFormat)
    {
        gpu = &g;
        PipelineOptions o{ Format };
        o.vertexShader = "shaders/tone";
        bright.init(g, "shaders/bright", o);
        o = { Format, SDL_GPU_TEXTUREFORMAT_INVALID, { 0, 8 } };
        o.vertexShader = Shaders + "Gaussian";
        shrink.init(g, Shaders + "BloomCone", o);
        blur.init(g, Shaders + "Gaussian", o);
        o.blend = true;
        add.init(g, Shaders + "AccGlare", o);
        o.blend = false;
        o.colour = targetFormat;
        o.writeAlpha = false;
        linear = targetFormat == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB || targetFormat == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
        if (linear)
        {
            o.attributes.clear();
            o.vertexShader = "shaders/tone";
            o.writeAlpha = true;
            ownMerge.init(g, "shaders/merge", o);
            o.writeAlpha = false;
            o.attributes = { 0, 8 };
            o.vertexShader = Shaders + "Gaussian";
        }
        merge.init(g, Shaders + "ToneMerge", o);
        smooth = g.createSampler(SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
        nearest = g.createSampler(SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
        // Position, then texture coordinates with v = 0 at the top
        quad.init(g, { -1, -1, 0, 1,  0, 1, 0, 0,   1, -1, 0, 1,  1, 1, 0, 0,   -1, 1, 0, 1,  0, 0, 0, 0,   1, 1, 0, 1,  1, 0, 0, 0 },
                  { 0, 1, 2, 2, 1, 3 });
        const Mat4 identity{ { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } };
        for (Pipeline* p : { &shrink, &blur, &add, &merge }) p->vp.set("_ModelviewProjection", identity);
        setLook({});
    }

    // Call resize afterwards.
    void setLook(const Look& l)
    {
        size = 1 << int(l.glareSize);
        level = l.glareLevel;
        white = l.whiteLevel;
        const float radius[3] = { l.glareRed, l.glareGreen, l.glareBlue };        float weights[Taps][4] = {};
        for (int c = 0; c < 3; c++)
        {
            float sum = 0;
            for (int i = 0; i < Taps; i++)
            {
                weights[i][c] = std::exp(-0.5f * i * i / (radius[c] * radius[c]));
                sum += weights[i][c] * (i ? 2 : 1);
            }
            for (auto& w : weights) w[c] /= sum;
        }
        for (int i = 0; i < Taps; i++) blur.fp.set(("_Weights" + std::to_string(i)).c_str(), weights[i], 4);

        // Each size is GLARE SUM POW times as strong as the one before, so the largest usually count most. In a video of
        // shot 0a on a PS3 the glow around Earth fades that slowly.
        float sum = 0;
        for (int i = 0; i < Levels; i++) sum += share[i] = std::pow(l.glarePower, float(i));
        for (float& x : share) x /= sum;
    }

    void resize(int w, int h, AutoExposure& exposure)
    {
        release();
        pixel[0] = 1.0f / w; pixel[1] = 1.0f / h;
        auto texture = [&](int x, int y)
        {
            textures.push_back(gpu->createTexture(x, y, Format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER));
            return textures.back();
        };
        auto whole = [&](int x, int y) { return Image{ texture(x, y), 0, 0, x, y, x, y }; };
        // Puts sizes first to last below each other in one texture.
        auto pack = [&](Image* images, int first, int last)
        {
            int wide = 0, high = 0;
            for (int i = first; i <= last; i++)
            {
                Image& m = images[i];
                m.w = std::max(1, size >> i); m.h = std::max(1, int(std::lround(double(size) * h / w / (1 << i))));
                m.x = Taps; m.y = high + Taps;
                wide = std::max(wide, m.w + 2 * Taps);
                high += m.h + 3 * Taps;   // also far enough apart for the blur
            }
            SDL_GPUTexture* t = texture(wide, high);
            for (int i = first; i <= last; i++) { images[i].texture = t; images[i].textureW = wide; images[i].textureH = high; }
        };
        // From the full picture down to at most twice the glow's size. Each step is at least a quarter as wide as the one before,
        // because the shaders see four pixels across, so that small bright spots are never missed.
        auto smaller = [&](int x, int y, int most)
        {
            const int by = x <= size * 2 ? 1 : most == 2 || x / 2 <= size * 2 || x % 4 || y % 4 ? 2 : 4;
            steps.push_back(whole(std::max(1, x / by), std::max(1, y / by)));
        };
        smaller(w, h, 2);
        while (steps.back().w > size * 2) { const Image last = steps.back(); smaller(last.w, last.h, 4); }
        // Starting to draw in another texture costs more on a phone than drawing these small pictures, so they share a few.
        // Two sizes can be made from the one before if they are exactly a half and a quarter of it.
        auto part = [](const Image& a, const Image& b, int n) { return a.w == b.w * n && a.h == b.h * n; };
        pack(source, 0, 0);
        for (int i = 1; i < Levels; i += together[i])
        {
            together[i] = 1;
            pack(source, i, i);
            if (i + 1 == Levels) break;
            pack(source, i + 1, i + 1);
            if (!part(source[i - 1], source[i], 2) || !part(source[i - 1], source[i + 1], 4)) continue;
            together[i] = 2;
            pack(source, i, i + 1);
        }
        pack(half, 0, Levels - 1);
        pack(blurred, 0, Levels - 1);
        total = whole(source[0].w, source[0].h);
        meterLevel = 0;
        while (source[meterLevel].w > 32) meterLevel++;
        exposure.resize(source[meterLevel].w, source[meterLevel].h);
    }

    void release()
    {
        if (!gpu) return;
        for (SDL_GPUTexture* t : textures) SDL_ReleaseGPUTexture(gpu->device, t);
        textures.clear();
        steps.clear();
    }

    // Adds the glow to a tone-mapped picture and writes the result to target.
    void draw(SDL_GPUCommandBuffer*& cmd, SDL_GPUTexture* picture, SDL_GPUTexture* target, bool enabled, AutoExposure& exposure)
    {
        bright.fp.set("params", { exposure.value, 1 / (white * white), 0.25f / steps[0].w, 0.25f / steps[0].h });
        bright.set("picture", picture, nearest);
        SDL_GPURenderPass* first = begin(cmd, steps[0].texture, SDL_GPU_LOADOP_DONT_CARE);
        bright.apply(cmd, first);
        SDL_DrawGPUPrimitives(first, 3, 1, 0, 0);
        SDL_EndGPURenderPass(first);
        stopwatch.step(*gpu, cmd, "bright");
        for (size_t i = 1; i < steps.size(); i++) shrinkTo(cmd, steps[i - 1], &steps[i], 1);
        shrinkTo(cmd, steps.back(), source, 1);
        for (int i = 1; i < Levels; i += together[i]) shrinkTo(cmd, source[i - 1], &source[i], together[i]);
        exposure.measure(cmd, source[meterLevel].texture, source[meterLevel].x, source[meterLevel].y);
        stopwatch.step(*gpu, cmd, "shrink");

        for (int down = 0; enabled && down < 2; down++)
        {
            SDL_GPURenderPass* pass = begin(cmd, (down ? blurred : half)[0].texture, SDL_GPU_LOADOP_CLEAR);
            for (int i = 0; i < Levels; i++)
            {
                const Image& from = down ? half[i] : source[i];
                blur.vp.set("_Offset", { down ? 0 : 1.0f / from.textureW, down ? 1.0f / from.textureH : 0 });
                blur.set("_TexSamp", from.texture, smooth);
                copy(cmd, pass, blur, from, (down ? blurred : half)[i], Taps);
            }
            SDL_EndGPURenderPass(pass);
        }
        SDL_GPURenderPass* pass = begin(cmd, total.texture, SDL_GPU_LOADOP_CLEAR);
        for (int i = 0; enabled && i < Levels; i++)
        {
            add.fp.set("_Weight", { share[i] });
            add.set("_TexSamp", blurred[i].texture, smooth);
            copy(cmd, pass, add, blurred[i], total, 0);
        }
        SDL_EndGPURenderPass(pass);
        stopwatch.step(*gpu, cmd, "blur");

        if (linear)
        {
            ownMerge.fp.set("params", { level, pixel[0], pixel[1], float(smoothing) });
            ownMerge.set("picture", picture, nearest);
            ownMerge.set("glow", total.texture, smooth);
            SDL_GPURenderPass* last = begin(cmd, target, SDL_GPU_LOADOP_DONT_CARE);
            ownMerge.apply(cmd, last);
            SDL_DrawGPUPrimitives(last, 3, 1, 0, 0);
            SDL_EndGPURenderPass(last);
            stopwatch.step(*gpu, cmd, "merge");
            return;
        }
        merge.fp.set("_GlareWeight", { level });
        merge.set("_Screen", picture, smooth);
        merge.set("_Glare", total.texture, smooth);
        run(cmd, merge, target, SDL_GPU_LOADOP_CLEAR);
        stopwatch.step(*gpu, cmd, "merge");
    }

private:
    // A picture in a part of a texture. Those that are blurred have a margin of Taps black pixels around them, because the
    // glow fades towards the edges of the picture in a video from a PS3. Without it, blurring would repeat the pixels along
    // the edges.
    struct Image
    {
        SDL_GPUTexture* texture = nullptr;
        int x = 0, y = 0, w = 0, h = 0;   // without the margin
        int textureW = 0, textureH = 0;
    };
    static constexpr SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    static constexpr int Levels = 8, Taps = 8;                           // TEX MAX MIP
    int size = 256;
    int meterLevel = 0;                                                  // the one 32 pixels wide
    float level = 1, pixel[2] = {};
    const std::string Shaders = "shaders/lib/glutils/";
    Gpu* gpu = nullptr;
    Pipeline bright, shrink, blur, add, merge, ownMerge;
    bool linear = false;   // the target turns light into sRGB, so ownMerge is used
    SDL_GPUSampler *smooth = nullptr, *nearest = nullptr;
    float white = 1;
    Mesh quad;
    float share[Levels] = {};   // of each size in the glow
    std::vector<SDL_GPUTexture*> textures;   // of all the images
    std::vector<Image> steps;
    Image source[Levels], half[Levels], blurred[Levels], total;
    int together[Levels] = {};   // how many sizes are made at once, from this one on

    SDL_GPURenderPass* begin(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPULoadOp load)
    {
        SDL_GPUColorTargetInfo t{};
        t.texture = target;
        t.clear_color = { 0, 0, 0, 1 };
        t.load_op = load;
        t.store_op = SDL_GPU_STOREOP_STORE;
        return SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
    }

    void run(SDL_GPUCommandBuffer* cmd, const Pipeline& p, SDL_GPUTexture* target, SDL_GPULoadOp load = SDL_GPU_LOADOP_DONT_CARE)
    {
        SDL_GPURenderPass* pass = begin(cmd, target, load);
        p.apply(cmd, pass);
        quad.draw(pass);
        SDL_EndGPURenderPass(pass);
    }

    // Draws one image, with this much of its margin, over another. The quad is the whole texture that the image is in, placed
    // so that the image lands in the right spot. The rest is cut off.
    void copy(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, Pipeline& p, const Image& from, const Image& to, int margin)
    {
        const float x = float(to.w) / from.w, y = float(to.h) / from.h;
        const float wide = from.textureW * x / to.textureW, high = from.textureH * y / to.textureH;
        const float left = 2 * (to.x - from.x * x) / to.textureW, top = 2 * (to.y - from.y * y) / to.textureH;
        p.vp.set("_ModelviewProjection", Mat4{ { { wide, 0, 0, left + wide - 1 }, { 0, high, 0, 1 - top - high }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } });
        const SDL_Rect part{ to.x - margin, to.y - margin, to.w + 2 * margin, to.h + 2 * margin };
        SDL_SetGPUScissor(pass, &part);
        p.apply(cmd, pass);
        quad.draw(pass);
    }

    // Makes smaller copies, which are in one texture.
    void shrinkTo(SDL_GPUCommandBuffer* cmd, const Image& from, const Image* to, int count)
    {
        SDL_GPURenderPass* pass = begin(cmd, to->texture, SDL_GPU_LOADOP_CLEAR);
        shrink.set("_Tex", from.texture, smooth);
        for (int i = 0; i < count; i++)
        {
            shrink.fp.set("_Step", { 0.25f * from.w / to[i].w / from.textureW, 0.25f * from.h / to[i].h / from.textureH });
            copy(cmd, pass, shrink, from, to[i], from.x * to[i].w / from.w);   // the smallest ones also spill into the margin
        }
        SDL_EndGPURenderPass(pass);
    }
};

// ---- the scene ----

// sun is a direction, moon a position, fovy the height of the picture in degrees (FOVY SPACE in EARTH.mnu)
struct View
{
    Vec3 eye, center, up, sun, moon = {};
    float fovy = 42.5f;
    float edges[4] = {};   // for an eye in a headset, instead of fovy: tangents of the angles to the left, right, bottom and top
    Vec3 disc = {};        // where the sun is drawn, if not in its real direction
};

Mat4 projection(const View& v, float aspect, float zn, float zf)
{
    const float left = v.edges[0], right = v.edges[1], bottom = v.edges[2], top = v.edges[3];
    Mat4 m = perspective(v.fovy, aspect, zn, zf);
    if (left == right) return m;
    m[0] = { 2 / (right - left), 0, (right + left) / (right - left), 0 };
    m[1] = { 0, 2 / (top - bottom), (top + bottom) / (top - bottom), 0 };
    return m;
}

// Where the moon is when it is this many degrees east of the sun. It stays near the plane of Earth's orbit, which
// is tilted by 23.4 degrees. The 5 degree tilt of its own orbit is placed so that there is never an eclipse.
Vec3 moonPosition(Vec3 sun, float degrees)
{
    const float Distance = 60.27f, Tilt = 23.44f * Pi / 180;
    Vec3 east = cross({ 0, 0, 1 }, sun);
    if (length(east) < 1e-4f) east = { 0, 1, 0 };
    east = normalize(east);
    Vec3 north = cross(sun, east);
    float c = std::min(1.0f, std::cos(Tilt) / std::max(1e-4f, north.z));
    Vec3 pole = north * c + east * std::sqrt(1 - c * c);
    float a = degrees * Pi / 180, latitude = -5.1f * Pi / 180 * std::cos(a);
    Vec3 inPlane = sun * std::cos(a) + cross(pole, sun) * std::sin(a);
    return (inPlane * std::cos(latitude) + pole * std::sin(latitude)) * Distance;
}

// Image axes of each cube face as seen from outside. South is up on faces 0-3.
struct Face { Vec3 center, right, down; };

Face cubeFace(int i)
{
    if (i < 4)
    {
        float lon = -135.0f + 90 * i;
        return { fromLonLat(lon, 0), fromLonLat(lon - 90, 0), { 0, 0, 1 } };
    }
    if (i == 4) return { { 0, 0, -1 }, fromLonLat(-45, 0), fromLonLat(45, 0) };
    return { { 0, 0, 1 }, fromLonLat(-45, 0), fromLonLat(-135, 0) };
}

// How bright the stars are; 1 is as on a PS3, which is hard to see on a screen but fine in a headset.
#ifdef EARTH_VR
constexpr float StarBrightness = 1;
#else
constexpr float StarBrightness = 2;
#endif

class Scene
{
public:
    Uint64 atmosphereTime = 0;   // nanoseconds spent on the scattering tables
    float starBrightness = StarBrightness;   // Sony's presets range from 0 to 10
    float moonSize = 1;          // 1 is its true size
    bool showMoon = false;
    bool glow = true;
    AutoExposure exposure;
    // Light left in a fade to black. The exposure is measured after it, so a new shot starts bright and settles, as on a PS3.
    float fade = 1;

    explicit Scene(Gpu& g) : gpu(g) {}

    // Only for a headset. More samples for each pixel would not help: Earth's bright rim is made by a shader, and so bright that
    // their average is still white. Measured against a picture four times as large, that made it worse.
    void setSmoothing(int amount) { bloom.smoothing = amount; }

    // Returns whether anything changed. Call it after init.
    bool setLook(const Look& l)
    {
        if (l == look) return false;
        look = l;
        specularOld = tableOld = starsOld = true;
        exposure.setLimits(look.minExposure, look.maxExposure);
        bloom.setLook(look);
        if (width) bloom.resize(width, height, exposure);
        return true;
    }

    // Finds the right exposure for a new picture by drawing it a few times where nobody sees it.
    void settle(const View& v, int w, int h)
    {
        check(SDL_WaitForGPUIdle(gpu.device));   // so that no older measurement is still on its way
        SDL_GPUTexture* hidden = gpu.createTexture(w, h, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
        for (int i = 0; i < 3; i++)
        {
            SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
            exposure.jump();
            draw(cmd, v, w, h, hidden, 0);
            exposure.submit(cmd);
            check(SDL_WaitForGPUIdle(gpu.device));
        }
        exposure.jump();
        SDL_ReleaseGPUTexture(gpu.device, hidden);
    }

    void init(SDL_GPUTextureFormat targetFormat)
    {
        format = targetFormat;
        for (SDL_GPUTextureFormat f : { SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D24_UNORM, SDL_GPU_TEXTUREFORMAT_D16_UNORM })
            if (SDL_GPUTextureSupportsFormat(gpu.device, f, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) { depthFormat = f; break; }

        PipelineOptions o{ HdrFormat, depthFormat, { 0 } };
        o.cull = o.depthWrite = true;
        earth.init(gpu, "shaders/lib/gaia/CubeEarthLayer", o);
        o = { HdrFormat, depthFormat, { 0, 8 } };
        o.blend = true;
        halo.init(gpu, "shaders/lib/atm/atm", o);
        o = { HdrFormat, depthFormat, { 0 } };
        o.blend = true;
        sunDisc.init(gpu, "shaders/lib/gaia/Sun", o);
        o.blend = false;
        o.cull = true;
        moon.init(gpu, "shaders/lib/gaia/Moon", o);
        o.cull = false;
        o.depthTest = false;
        o.writeAlpha = false;   // STARS IN HDR is 0 in every EARTH.mnu: stars do not glow
        o.vertexShader = "shaders/lib/gaia/TiledStars";
        stars.init(gpu, "shaders/lib/gaia/TiledStarsCopy", o);
        starLight.init(gpu, "shaders/lib/gaia/TiledStars", { HdrFormat, SDL_GPU_TEXTUREFORMAT_INVALID, { 0 } });
        tone.init(gpu, "shaders/tone", { HdrFormat });
        bloom.init(gpu, targetFormat);
        PipelineOptions table{ HdrFormat };
        table.vertexShader = "shaders/tone";
        exposureTable.init(gpu, "shaders/exposure", table);
        widerStars.init(gpu, "shaders/stars", table);
        exposure.init(gpu);

        smooth = gpu.createSampler(SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
        repeat = gpu.createSampler(SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_REPEAT);
        nearest = gpu.createSampler(SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_REPEAT);
        surface = gpu.createSampler(SDL_GPU_FILTER_LINEAR, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE, 8);

        for (int i = 0; i < 6; i++)
        {
            std::string n = std::to_string(i) + ".png";
            ground[i] = gpu.loadImage(root + "textures/ground_cm_" + n);
            specular[i] = gpu.loadImage(root + "textures/specular_" + n);
            clouds[i] = gpu.loadImage(root + "textures/clouds_" + n);
        }
        sunDepth.load(readFile(root + "textures/optical_depth.dump"));
        groundLight.load(readFile(root + "textures/ground_light.dump"));
        makeGrid();
        makeHalo();
        makeExposureTables();
        makeStars();
        makeSun();
        makeMoon();
        noise = floatTexture(4, 4, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, std::vector<float>(4 * 4 * 4, 0.0f));
    }

    ~Scene()
    {
        SDL_ReleaseGPUTexture(gpu.device, hdrColour);
        SDL_ReleaseGPUTexture(gpu.device, hdrDepth);
        SDL_ReleaseGPUTexture(gpu.device, toned);
        bloom.release();
        exposure.release();
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    // Submit the command buffer with exposure.submit afterwards.
    void draw(SDL_GPUCommandBuffer*& cmd, const View& v, int w, int h, SDL_GPUTexture* target, float seconds)
    {
        prepare(cmd, v, w, h, seconds);
        drawPicture(cmd, v, w, h, target);
    }

    // The same for the two eyes of a headset. They are so close together that they share the scattering tables, which are made
    // for the point between them, and the exposure.
    void drawEyes(SDL_GPUCommandBuffer*& cmd, const View& between, const View (&eyes)[2], int w, int h, SDL_GPUTexture* const (&targets)[2], float seconds)
    {
        cycling = false;   // or there would be several copies of these large pictures
        prepare(cmd, between, w, h, seconds);
        for (int i = 0; i < 2; i++) drawPicture(cmd, eyes[i], w, h, targets[i]);
    }

private:
    void prepare(SDL_GPUCommandBuffer*& cmd, const View& v, int w, int h, float seconds)
    {
        resize(w, h);
        exposure.update(seconds);
        updateExposureTable(cmd);
        stopwatch.step(gpu, cmd, "exposure table");
#ifndef EARTH_VR
        const float wider = std::clamp(1080.0f / h, 1.0f, 2.0f);   // stars get no fewer pixels than on a 1080p screen, down to 540 lines
        if (wider != starWidth) { starWidth = wider; starsOld = true; }
#endif
        if (starsOld) updateStars(cmd);
        Uint64 start = SDL_GetTicksNS();
        copyPass = SDL_BeginGPUCopyPass(cmd);
        updateAtmosphere(v);
        if (specularOld) updateSpecularTable();
        SDL_EndGPUCopyPass(copyPass);
        atmosphereTime += SDL_GetTicksNS() - start;
        stopwatch.add("scattering tables");
        stopwatch.step(gpu, cmd, "upload");
    }

    void drawPicture(SDL_GPUCommandBuffer*& cmd, const View& v, int w, int h, SDL_GPUTexture* target)
    {
        setAxes(v);
        SDL_GPUColorTargetInfo colour{};
        colour.texture = hdrColour;
        colour.clear_color = { 0, 0, 0, 0 };       // alpha is glow
        colour.load_op = SDL_GPU_LOADOP_CLEAR;
        colour.store_op = SDL_GPU_STOREOP_STORE;
        colour.cycle = cycling;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = hdrDepth;
        depth.clear_depth = 1;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = cycling;
        float altitude = length(v.eye) - 1;
        Mat4 mvp = multiply(projection(v, float(w) / h, std::max(0.0005f, altitude * 0.2f), length(v.eye) + 2), lookAt(v.eye, v.center, v.up));
        // The same view for things that are infinitely far away
        Mat4 sky = multiply(projection(v, float(w) / h, 0.1f, 10), lookAt({ 0, 0, 0 }, v.center - v.eye, v.up));
        const bool withMoon = placeMoon(v, sky);
        depth.store_op = withMoon ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colour, 1, &depth);
        drawStars(cmd, pass, v, sky);
        drawEarth(cmd, pass, v, mvp);
        drawHalo(cmd, pass, v, mvp);
        drawSun(cmd, pass, v, sky);
        SDL_EndGPURenderPass(pass);
        stopwatch.step(gpu, cmd, "scene");

        toneMap(cmd, withMoon ? 1 : fade);
        if (withMoon)
        {
            // Sony's moon shader reads the tone-mapped picture behind it, so it needs a pass of its own.
            colour.load_op = SDL_GPU_LOADOP_LOAD;
            depth.load_op = SDL_GPU_LOADOP_LOAD;
            depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
            colour.cycle = depth.cycle = false;
            pass = SDL_BeginGPURenderPass(cmd, &colour, 1, &depth);
            moon.apply(cmd, pass);
            ball.draw(pass);
            SDL_EndGPURenderPass(pass);
            toneMap(cmd, fade);
        }
        stopwatch.step(gpu, cmd, withMoon ? "tone and moon" : "tone");
        bloom.draw(cmd, toned, target, glow, exposure);           // after tone mapping, as TONEBEFORE in HDR.mnu says
    }

    static constexpr SDL_GPUTextureFormat HdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    bool cycling = true;   // draws the next picture on another texture while the GPU is still busy with this one
    Gpu& gpu;
    SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    Pipeline earth, halo, stars, starLight, widerStars, sunDisc, moon, tone, exposureTable;
    Bloom bloom;
    Look look;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;   // of the finished picture
    float tableExposure = 0;                      // that the exposure table was made for
    bool specularOld = true, tableOld = true, starsOld = true;     // the look has changed since these were made
    SDL_GPUSampler *smooth = nullptr, *repeat = nullptr, *nearest = nullptr, *surface = nullptr;
    SDL_GPUTexture *hdrColour = nullptr, *hdrDepth = nullptr, *toned = nullptr;
    SDL_GPUTexture *expose0 = nullptr, *expose1 = nullptr, *noise = nullptr;
    SDL_GPUTexture *starTile = nullptr, *litStars = nullptr, *wideStars = nullptr, *disc = nullptr, *smallDisc = nullptr, *moonMap = nullptr, *black = nullptr;
    SDL_GPUTexture *ground[6], *specular[6], *clouds[6];
    Lookup earthIv, earthIe, spaceIv, specPow;
    SDL_GPUCopyPass* copyPass = nullptr;   // open while the lookups are updated
    Mesh grid, ring, starFace, starSquare, square, ball;
    atmosphere::SunDepth sunDepth;
    atmosphere::GroundLight groundLight;
    Vec3 axisX{}, axisY{}, axisZ{};
    float thetaMax = 0;
    int width = 0, height = 0;

    SDL_GPUTexture* floatTexture(int w, int h, SDL_GPUTextureFormat format, const std::vector<float>& values, bool mipmaps = false)
    {
        std::vector<Uint16> half = toHalf(values);
        return gpu.loadTexture(w, h, format, half.data(), Uint32(half.size() * 2), mipmaps);
    }

    void makeGrid()
    {
        // In square parts with vertices of their own, so that the parts nobody can see need not be drawn.
        const int N = 128 / GridParts;
        std::vector<float> v;
        std::vector<unsigned> idx;
        for (int part = 0; part < GridParts * GridParts; part++)
        {
            const unsigned first = unsigned(v.size() / 4);
            for (int y = 0; y <= N; y++)
                for (int x = 0; x <= N; x++)
                {
                    float fx = float(part % GridParts * N + x) / (N * GridParts), fy = float(part / GridParts * N + y) / (N * GridParts);
                    v.insert(v.end(), { fx, fy, fx, fy });   // zw is the coarser position for level-of-detail blending
                }
            for (unsigned y = 0; y < N; y++)
                for (unsigned x = 0; x < N; x++)
                {
                    unsigned a = first + y * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1;
                    idx.insert(idx.end(), { a, c, b, b, c, d });
                }
        }
        grid.init(gpu, v, idx);
    }

    static constexpr int GridParts = 4;   // along each side of a cube face

    // Whether any of a part of a cube face can be seen: it is not beyond the horizon, nor outside the picture.
    bool visible(const Face& f, int part, const Mat4& mvp) const
    {
        auto point = [&](float x, float y) { return normalize(f.center + f.right * (2 * x / GridParts - 1) + f.down * (2 * y / GridParts - 1)); };
        const float x = float(part % GridParts), y = float(part / GridParts);
        const Vec3 middle = point(x + 0.5f, y + 0.5f);
        float radius = 0;
        for (int i = 0; i < 4; i++) radius = std::max(radius, length(point(x + (i & 1), y + (i >> 1)) - middle));
        radius *= 1.01f;
        const float angle = 2 * std::asin(std::min(1.0f, radius / 2));
        if (std::acos(std::clamp(dot(middle, axisZ), -1.0f, 1.0f)) - angle > thetaMax + 0.01f) return false;
        for (int side = 0; side < 4; side++)
        {
            float plane[4];
            for (int k = 0; k < 4; k++) plane[k] = mvp[3][k] + (side & 1 ? -1 : 1) * mvp[side / 2][k];
            const Vec3 n{ plane[0], plane[1], plane[2] };
            if (dot(n, middle) + plane[3] < -radius * length(n)) return false;
        }
        return true;
    }

    void makeHalo()
    {
        // The vertex shader places each ring where a sphere of radius pos.w is tangent to the view.
        const int Shells = 24, Segments = 256;
        std::vector<float> v;
        std::vector<unsigned> idx;
        for (int s = 0; s <= Shells; s++)
            for (int a = 0; a <= Segments; a++)
            {
                float t = float(s) / Shells, phi = 2 * Pi * a / Segments - Pi;
                // The first ring sits just inside the globe so that no gap shows along its edge.
                v.insert(v.end(), { 0, 0, 0, s == 0 ? 0.9995f : 1 + (atmosphere::Top - 1) * t });
                v.insert(v.end(), { std::fabs(phi) / Pi, t, std::cos(phi), std::sin(phi) });
            }
        for (unsigned s = 0; s < Shells; s++)
            for (unsigned a = 0; a < Segments; a++)
            {
                unsigned p = s * (Segments + 1) + a, q = p + Segments + 1;
                idx.insert(idx.end(), { p, q, p + 1, p + 1, q, q + 1 });
            }
        ring.init(gpu, v, idx);
    }

    void makeStars()
    {
        // One cube face in four quarters. The shader mirrors the star tile for each, using the quarter number in w.
        std::vector<float> v;
        std::vector<Uint32> idx;
        const float corners[4][2] = { { 0, 0 }, { -1, 0 }, { -1, -1 }, { 0, -1 } };
        for (int q = 0; q < 4; q++)
        {
            Uint32 first = Uint32(v.size() / 4);
            for (int i = 0; i < 4; i++) v.insert(v.end(), { corners[q][0] + (i & 1), corners[q][1] + (i >> 1), 0, float(q) });
            idx.insert(idx.end(), { first, first + 1, first + 2, first + 2, first + 1, first + 3 });
        }
        starFace.init(gpu, v, idx);
        // The whole tile, upright; quarter 2 is the one that is not mirrored.
        starSquare.init(gpu, { 0, 0, 0, 2, 1, 0, 0, 2, 0, 1, 0, 2, 1, 1, 0, 2 }, { 0, 1, 2, 2, 1, 3 });
        starTile = gpu.loadImage(root + "textures/stars.png", false);
        litStars = gpu.createTexture(StarTileSize, StarTileSize, HdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        gpu.textures.push_back(litStars);
        wideStars = gpu.createTexture(StarTileSize, StarTileSize, HdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        gpu.textures.push_back(wideStars);
    }

    static constexpr int StarTileSize = 1024;
    float starWidth = 1;   // how many times as wide the stars are

    // Turns the star tile into light, texel by texel. Doing this before the tile is smoothed onto the sky, as Sony's
    // TiledStarsCopy shader shows, keeps the stars round: the brightness curve is so steep that it would otherwise
    // squeeze them into thin lines.
    void updateStars(SDL_GPUCommandBuffer* cmd)
    {
        starsOld = false;
        // Matched to a video of shot 0a on a PS3. What Sony's program did to STARS FACTOR before the shader is not known.
        const float Scale = 1 / 10.0f;
        starLight.fp.set("_Brightness", { look.starsFactor * Scale * starBrightness, look.starsPower });
        starLight.fp.set("_Whiteness", { look.starsWhiteness });
        starLight.vp.set("_ModelviewProjection", Mat4{ { { 2, 0, 0, -1 }, { 0, -2, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 0, 1 } } });
        starLight.set("_Tex", starTile, nearest);
        starLight.set("preexpose_ExposeTex1", expose1, repeat);
        starLight.set("preexpose_ExposeTex0", expose0, repeat);
        SDL_GPUColorTargetInfo t{};
        t.texture = litStars;
        t.load_op = SDL_GPU_LOADOP_CLEAR;
        t.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
        starLight.apply(cmd, pass);
        starSquare.draw(pass);
        SDL_EndGPURenderPass(pass);
        if (starWidth <= 1) return;
        widerStars.fp.set("params", { starWidth, 1.0f / StarTileSize });
        widerStars.set("stars", litStars, nearest);
        t.texture = wideStars;
        pass = SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
        widerStars.apply(cmd, pass);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    static constexpr float SunRadius = 0.75f * Pi / 360;   // so 0.75 degrees wide, matched to videos of shots 1 and 8 on a PS3. The real sun is 0.5.

    void makeSun()
    {
        square.init(gpu, { -1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1 }, { 0, 1, 2, 2, 1, 3 });
        black = floatTexture(1, 1, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, { 0, 0, 0, 1 });

        // Sony's disc, times BRIGHTNESS in SUN.mnu, and a factor that makes the glow in shot 8 as strong as in a video from a PS3
        SDL_Surface* image = loadSurface(root + "textures/sun_disc.png");
        std::vector<float> t(image->w * image->h * 4, 1.0f);
        const Uint8* pixels = static_cast<const Uint8*>(image->pixels);
        for (int y = 0; y < image->h; y++)
            for (int x = 0; x < image->w; x++)
                for (int c = 0; c < 3; c++) t[(y * image->w + x) * 4 + c] = pixels[y * image->pitch + x * 4 + c] / 255.0f * 3.4f * 2.7f;
        disc = floatTexture(image->w, image->h, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, t, true);
        SDL_DestroySurface(image);
    }

    // The same disc for a headset, where it is only about 10 pixels wide. Sony's fills its square, and is so bright that pixels
    // it hardly touches turn white too, so it looked like a square with round corners. This one has room around it, and each
    // size has an edge of its own that is still smooth after tone mapping.
    static constexpr float DiscRoom = 1.25f;   // width of the square, in discs

    void makeSmallSun()
    {
        const int N = 256, Levels = 7;
        smallDisc = gpu.createTexture(N, N, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTUREUSAGE_SAMPLER, Levels);
        gpu.textures.push_back(smallDisc);
        std::vector<float> values;
        for (int n = N; n > N >> Levels; n /= 2)
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++)
                {
                    const float dx = x + 0.5f - n * 0.5f, dy = y + 0.5f - n * 0.5f;
                    const float inside = std::clamp((n * 0.5f / DiscRoom - std::sqrt(dx * dx + dy * dy)) / 1.5f + 0.5f, 0.0f, 1.0f);
                    const float light = std::pow(inside, 3.0f) * 3.4f * 2.7f;
                    values.insert(values.end(), { light, light, light, 1 });
                }
        const std::vector<Uint16> half = toHalf(values);
        const Uint32 size = Uint32(half.size() * 2);
        SDL_GPUTransferBuffer* transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
        gpu.fill(transfer, half.data(), size);
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo from{};
        from.transfer_buffer = transfer;
        for (int level = 0; level < Levels; level++)
        {
            SDL_GPUTextureRegion to{};
            to.texture = smallDisc;
            to.mip_level = level;
            to.w = to.h = N >> level; to.d = 1;
            SDL_UploadToGPUTexture(pass, &from, &to, false);
            from.offset += to.w * to.h * 8;
        }
        SDL_EndGPUCopyPass(pass);
        SDL_ReleaseGPUTransferBuffer(gpu.device, transfer);
        check(SDL_SubmitGPUCommandBuffer(cmd));
    }

    // Sony's moon texture is not in earth.qrc. The moon is only some pixels wide, so its seas are drawn as soft discs.
    static float moonBrightness(Vec3 p, float blur)
    {
        struct Spot { float lat, lon, radius; };   // degrees
        static const Spot seas[] = {
            { 33, -16, 18.5f }, { 28, 17.5f, 11 }, { 8.5f, 31, 14 }, { 17, 59, 8.5f }, { -8, 51, 13 }, { -15, 35, 5.5f },   // Imbrium to Nectaris
            { -21, -17, 11 }, { -24, -39, 6.5f }, { -10, -23, 6 }, { 7.5f, -31, 8 }, { 13, 3.5f, 4 },                      // Nubium to Vaporum
            { 18, -57, 17 }, { 36, -56, 11 }, { -4, -50, 12 }, { 5, -42, 10 },                                           // Oceanus Procellarum
            { 57, -35, 5 }, { 58, -15, 5 }, { 57, 5, 5 }, { 55, 25, 5 },                                                 // Frigoris
            { -19, -93, 5 }, { 27, 148, 4.5f }, { -34, 163, 5 } };                                                       // far side
        auto inside = [&](const Spot& s)
        {
            float angle = std::acos(std::clamp(dot(p, fromLonLat(s.lon, s.lat)), -1.0f, 1.0f)) * 180 / Pi;
            float t = std::clamp((s.radius - angle) / blur + 0.5f, 0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        };
        float sea = 0;
        for (const Spot& s : seas) sea = std::max(sea, inside(s));
        return 0.75f - 0.35f * sea + 0.2f * inside({ -43, -11, 3 });   // Tycho is brighter
    }

    void makeMoon()
    {
        const int N = 64, Levels = 7;
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_CUBE;
        info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = info.height = N;
        info.layer_count_or_depth = 6;
        info.num_levels = Levels;
        moonMap = check(SDL_CreateGPUTexture(gpu.device, &info));
        gpu.textures.push_back(moonMap);

        std::vector<Uint8> pixels;
        std::vector<SDL_GPUTextureRegion> regions;
        std::vector<Uint32> offsets;
        for (int level = 0; level < Levels; level++)
            for (int face = 0; face < 6; face++)
            {
                int n = N >> level;
                SDL_GPUTextureRegion r{};
                r.texture = moonMap;
                r.mip_level = level; r.layer = face;
                r.w = r.h = n; r.d = 1;
                regions.push_back(r);
                offsets.push_back(Uint32(pixels.size()));
                for (int y = 0; y < n; y++)
                    for (int x = 0; x < n; x++)
                    {
                        float s = (x + 0.5f) / n * 2 - 1, t = (y + 0.5f) / n * 2 - 1;
                        const Vec3 d[6] = { { 1, -t, -s }, { -1, -t, s }, { s, 1, t }, { s, -1, -t }, { s, -t, 1 }, { -s, -t, -1 } };
                        float b = moonBrightness(normalize(d[face]), std::max(4.0f, 90.0f / n)) * 255;
                        pixels.insert(pixels.end(), { Uint8(b), Uint8(b * 0.97f), Uint8(b * 0.92f), 255 });
                    }
            }
        SDL_GPUTransferBuffer* transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, Uint32(pixels.size()));
        gpu.fill(transfer, pixels.data(), Uint32(pixels.size()));
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        for (size_t i = 0; i < regions.size(); i++)
        {
            SDL_GPUTextureTransferInfo from{};
            from.transfer_buffer = transfer;
            from.offset = offsets[i];
            SDL_UploadToGPUTexture(pass, &from, &regions[i], false);
        }
        SDL_EndGPUCopyPass(pass);
        SDL_ReleaseGPUTransferBuffer(gpu.device, transfer);
        check(SDL_SubmitGPUCommandBuffer(cmd));

        const Uint32 Across = 48, Down = 24;
        std::vector<float> v;
        std::vector<Uint32> idx;
        for (Uint32 y = 0; y <= Down; y++)
            for (Uint32 x = 0; x <= Across; x++)
            {
                Vec3 p = fromLonLat(360.0f * x / Across, 90 - 180.0f * y / Down);
                v.insert(v.end(), { p.x, p.y, p.z, 1 });
            }
        for (Uint32 y = 0; y < Down; y++)
            for (Uint32 x = 0; x < Across; x++)
            {
                Uint32 a = y * (Across + 1) + x, b = a + 1, c = a + Across + 1, d = c + 1;
                idx.insert(idx.end(), { a, c, b, b, c, d });
            }
        ball.init(gpu, v, idx);
    }

    void updateSpecularTable()
    {
        // x = cosine between reflection and sun, y = specular map (1 = sea)
        const int W = 512, H = 64;
        std::vector<float> t(W * H * 4);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                float sea = float(y) / (H - 1), c = float(x) / (W - 1);
                float albedo = look.landAlbedo + (look.seaAlbedo - look.landAlbedo) * sea, power = look.landPower + (look.seaPower - look.landPower) * sea;
                t[(y * W + x) * 4] = albedo * std::pow(c, power);   // in a video of shot 4 on a PS3 the reflection is exactly this strong
            }
        specPow.update(gpu, copyPass, W, H, t);
        specularOld = false;
    }

    static constexpr int ExposureSize = 1024;

    void makeExposureTables()
    {
        // The shaders look up colour * 8 in texels. These tables return the colour unchanged. The last row and
        // column stand for texel -1 so that, with repeat wrapping, values below half a texel stay exact.
        // Every entry is an odd number of sixteenths below 128, which a 16-bit float holds exactly.
        const int N = ExposureSize;
        std::vector<float> a(N * N * 4);
        auto value = [](int i) { return ((i == N - 1 ? -1 : i) + 0.5f) / 8; };
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++)
            {
                a[(y * N + x) * 4] = value(x);       // red
                a[(y * N + x) * 4 + 1] = value(y);   // green
            }
        expose0 = floatTexture(N, N, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, a);
        // Blue, and the glow, which depends on the exposure
        expose1 = gpu.createTexture(N, N, HdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        gpu.textures.push_back(expose1);
    }

    void updateExposureTable(SDL_GPUCommandBuffer* cmd)
    {
        if (!tableOld && std::fabs(exposure.value - tableExposure) < 0.001f) return;
        tableOld = false;
        tableExposure = exposure.value;
        SDL_GPUColorTargetInfo t{};
        t.texture = expose1;
        t.load_op = SDL_GPU_LOADOP_DONT_CARE;
        t.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
        exposureTable.fp.set("params", { tableExposure, look.whiteLevel, look.glareThreshold, float(ExposureSize) });
        exposureTable.apply(cmd, pass);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    void resize(int w, int h)
    {
        if (w == width && h == height) return;
        width = w; height = h;
        SDL_ReleaseGPUTexture(gpu.device, hdrColour);
        SDL_ReleaseGPUTexture(gpu.device, hdrDepth);
        SDL_ReleaseGPUTexture(gpu.device, toned);
        hdrColour = hdrDepth = toned = nullptr;
        hdrColour = gpu.createTexture(w, h, HdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        hdrDepth = gpu.createTexture(w, h, depthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
        toned = gpu.createTexture(w, h, HdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        bloom.resize(w, h, exposure);
    }

    // The lookups use a frame whose z axis points at the eye, with the sun in the xz plane. x is then the
    // azimuth from the sun and y the angle from the point below the eye.
    void setAxes(const View& v)
    {
        axisZ = normalize(v.eye);
        Vec3 s = v.sun - axisZ * dot(v.sun, axisZ);
        if (length(s) < 1e-4f) s = std::fabs(axisZ.z) < 0.9f ? cross(axisZ, { 0, 0, 1 }) : cross(axisZ, { 1, 0, 0 });
        axisX = normalize(s);
        axisY = cross(axisZ, axisX);
        thetaMax = std::acos(1 / length(v.eye));
    }

    void updateAtmosphere(const View& v)
    {
        using namespace atmosphere;
        setAxes(v);
        const float d = length(v.eye);
        Vec3 beta = atmosphere::beta();
        auto position = [&](float theta, float phi)
        {
            return axisZ * std::cos(theta) + (axisX * std::cos(phi) + axisY * std::sin(phi)) * std::sin(theta);
        };
        auto entry = [&](Vec3 dir) { return v.eye + dir * std::max(0.0f, hit(v.eye, dir, Top, false)); };

        // 1 while the sun is at or behind Earth's edge, and 0 once it is 4 degrees clear of it
        const float sunAbove = (std::acos(std::clamp(-dot(axisZ, v.sun), -1.0f, 1.0f)) - std::asin(1 / d)) * 180 / Pi;
        const float sunset = std::clamp(1 - sunAbove / 4, 0.0f, 1.0f);

        const int W = 64, H = 32;
        std::vector<float> iv(W * H * 4), space(W * H * 4), ie(256 * 4);
        Vec3 around[W];
        for (int x = 0; x < W; x++)
        {
            const float phi = Pi * (x + 0.5f) / W;
            around[x] = axisX * std::cos(phi) + axisY * std::sin(phi);
        }
        for (int y = 0; y < H; y++)
        {
            const float t = (y + 0.5f) / H, theta = thetaMax * t;
            // Halo: the ray that just touches a sphere of radius r. The 0.75 is matched to a video of shot 1 on a PS3.
            const float r = 1 + (Top - 1) * t * 0.75f, theta2 = std::acos(std::min(1.0f, r / d));
            Vec3 near[W], far[W], near2[W], far2[W], light[W], light2[W];
            for (int x = 0; x < W; x++)
            {
                far[x] = axisZ * std::cos(theta) + around[x] * std::sin(theta);
                near[x] = entry(normalize(far[x] - v.eye));
                const Vec3 dir = normalize((axisZ * std::cos(theta2) + around[x] * std::sin(theta2)) * r - v.eye);
                near2[x] = entry(dir);
                far2[x] = v.eye + dir * hit(v.eye, dir, Top, true);
            }
            inScatter(sunDepth, near, far, v.sun, light);
            inScatter(sunDepth, near2, far2, v.sun, light2);
            for (int x = 0; x < W; x++)
            {
                float* o = &iv[(y * W + x) * 4];
                o[0] = light[x].x; o[1] = light[x].y; o[2] = light[x].z; o[3] = groundLight.encode(dot(far[x], v.sun));
                // At sunset, with the sun behind it, the halo is cream, not blue, in the same video.
                const float behind = sunset * std::pow(std::max(dot(normalize(far2[x] - v.eye), v.sun), 0.0f), 8.0f);
                float* a = &space[(y * W + x) * 4];
                a[0] = light2[x].x * (1 - 0.1f * behind); a[1] = light2[x].y * (1 - 0.08f * behind); a[2] = light2[x].z * (1 - 0.26f * behind); a[3] = 1;
            }
        }
        // Towards Earth's edge the haze over the ground blends into the haze just outside it, as in Sony's atm_horiz
        // shader. This makes the bright rim. A little light from higher up makes the orange haze golden, as in the video.
        for (int y = 0; y < H; y++)
        {
            float t = std::clamp(((y + 0.5f) / H - (1 - HorizonBleed)) / HorizonBleed, 0.0f, 1.0f);
            t = t * t * (3 - 2 * t);
            for (int x = 0; x < W; x++)
                for (int c = 0; c < 3; c++)
                {
                    float& ground = iv[(y * W + x) * 4 + c];
                    float edge = space[x * 4 + c] * 0.82f + space[(W + x) * 4 + c] * 0.18f;
                    ground += (edge - ground) * t;
                }
        }
        // Sony's atm_filter shader smooths the tables. How much is not known; this is matched to a video of shot 1 on a PS3.
        // It mixes the orange haze near the ground with the blue above it.
        auto smoothen = [&](std::vector<float>& table, float width)
        {
            const std::vector<float> old = table;
            for (int y = 0; y < H; y++)
            {
                float weights[H], sum = 0;
                for (int k = 0; k < H; k++)
                {
                    float e = (k - y) / (H * width);
                    sum += weights[k] = std::exp(-0.5f * e * e);
                }
                float row[W * 4] = {};
                for (int k = 0; k < H; k++)
                {
                    const float weight = weights[k] / sum;
                    if (weight < 1e-7f) continue;
                    const float* from = &old[k * W * 4];
                    for (int x = 0; x < W * 4; x++) row[x] += weight * from[x];
                }
                for (int x = 0; x < W * 4; x++) if (x % 4 != 3) table[y * W * 4 + x] = row[x];
            }
        };
        smoothen(iv, 0.03f);
        smoothen(space, 0.06f);
        // Bright haze is made brighter still, as in Sony's atm_filter shader. That its limit is BLUR BOOST is a guess, but
        // it brings the rim closer to the video.
        for (auto* table : { &iv, &space })
            for (size_t i = 0; i < table->size(); i++)
                if (i % 4 != 3)
                {
                    float& haze = (*table)[i];
                    haze *= 1 + std::min(1.0f, haze / BlurBoost) * (1 / BlurBoost - 1);
                }
        for (int x = 0; x < 256; x++)
        {
            float c = 1 / d + (1 - 1 / d) * (x + 0.5f) / 256;
            Vec3 p = position(std::acos(c), 0), dir = normalize(p - v.eye);
            Vec3 t = exp(beta * -opticalDepth(entry(dir), p, 48));
            float* o = &ie[x * 4];
            o[0] = t.x; o[1] = t.y; o[2] = t.z; o[3] = 1;
        }
        earthIv.update(gpu, copyPass, W, H, iv);
        spaceIv.update(gpu, copyPass, W, H, space);
        earthIe.update(gpu, copyPass, 256, 1, ie);
    }

    void drawEarth(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const View& v, const Mat4& mvp)
    {
        Mat4 toEye = { { { axisX.x, axisX.y, axisX.z, 0 }, { axisY.x, axisY.y, axisY.z, 0 }, { axisZ.x, axisZ.y, axisZ.z, 0 }, { 0, 0, 0, 1 } } };
        const float whole[4] = { 0, 0, 1, 2 };   // offset, scale, and the width of the texture on the unit cube
        earth.vp.set("_OffsetAndScaleEarthCurrent", whole, 4);
        earth.vp.set("_OffsetAndScaleEarthPrevious", whole, 4);
        earth.vp.set("_OffsetAndScaleSpecular", whole, 4);
        earth.vp.set("_OffsetAndScaleCloud", whole, 4);
        earth.vp.set("_LOD", { 1000, 1001 });     // no level-of-detail blending
        earth.vp.set("_MVP", mvp);
        earth.vp.set("_MVPLast", mvp);
        earth.vp.set("_FunkyRot", toEye);
        earth.vp.set("_Setupx", { 1, 0, 0 });
        earth.vp.set("_Setupz", { 0, 0, 1 });
        earth.vp.set("_Eye", { v.eye.x, v.eye.y, v.eye.z, 1 });
        earth.vp.set("_SunDirection", { v.sun.x, v.sun.y, v.sun.z, 0 });
        earth.vp.set("_Params", { thetaMax, std::cos(thetaMax), 0, 0 });

        // Sunlight on the ground is column y - column x * lookup alpha.
        Mat4 stuff{};
        stuff[0][0] = groundLight.slope.x; stuff[1][0] = groundLight.slope.y; stuff[2][0] = groundLight.slope.z;
        stuff[0][1] = groundLight.offset.x; stuff[1][1] = groundLight.offset.y; stuff[2][1] = groundLight.offset.z;
        earth.fp.set("_EarthStuff", stuff);
        earth.fp.set("_Attn", { look.groundBrightness, look.hazeSky });
        earth.fp.set("_SunDirection", { v.sun.x, v.sun.y, v.sun.z, 0 });
        const float far = std::clamp((length(v.eye) - 2.1f) / (6.1f - 2.1f), 0.0f, 1.0f);   // NEAR ALT, FAR ALT
        const float parallax = look.cloudParallaxNear + (look.cloudParallax - look.cloudParallaxNear) * far;
        const float shadow = look.cloudShadowNear + (look.cloudShadow - look.cloudShadowNear) * far;
        earth.fp.set("_CloudParams", { parallax, look.cloudParallaxBias, look.cloudBlend, look.cloudBrightness });
        earth.fp.set("_CloudShadowAndStretch", { shadow, 1, 0, 0 });     // SHADOW STREN

        earth.set("_AtmEarthIv", earthIv.texture, smooth);
        earth.set("_AtmEarthIeCst", earthIe.texture, smooth);
        earth.set("_SpecPow", specPow.texture, smooth);
        earth.set("preexpose_Noise", noise, nearest);
        earth.set("preexpose_ExposeTex1", expose1, repeat);
        earth.set("preexpose_ExposeTex0", expose0, repeat);
        for (int i = 0; i < 6; i++)
        {
            // Columns of _Pos are the four corners, clockwise from the top left of the image.
            Face f = cubeFace(i);
            Vec3 c[4] = { f.center - f.right - f.down, f.center + f.right - f.down, f.center + f.right + f.down, f.center - f.right + f.down };
            Mat4 corners{};
            for (int k = 0; k < 4; k++) { corners[0][k] = c[k].x; corners[1][k] = c[k].y; corners[2][k] = c[k].z; corners[3][k] = 1; }
            std::array<bool, GridParts * GridParts> seen;
            for (int part = 0; part < int(seen.size()); part++) seen[part] = visible(f, part, mvp);
            if (std::none_of(seen.begin(), seen.end(), [](bool s) { return s; })) continue;
            earth.vp.set("_Pos", corners);
            earth.set("_EarthCurrentTex", ground[i], surface);
            earth.set("_EarthPreviousTex", ground[i], surface);
            earth.set("_CloudTex", clouds[i], surface);
            earth.set("_SpecularTex", specular[i], surface);
            earth.apply(cmd, pass);
            for (int part = 0; part < int(seen.size());)
            {
                const int first = part;
                while (part < int(seen.size()) && seen[part]) part++;
                const Uint32 size = grid.count / Uint32(seen.size());
                if (part > first) grid.draw(pass, first * size, (part - first) * size);
                else part++;
            }
        }
    }

    void drawHalo(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const View& v, const Mat4& mvp)
    {
        halo.vp.set("_ModelviewProjection", mvp);
        halo.vp.set("_Eye", { v.eye.x, v.eye.y, v.eye.z, 1 });
        halo.vp.set("_Setupx", axisX);
        halo.vp.set("_Setupy", axisY);
        halo.vp.set("_Setupz", axisZ);
        // Degrees the sun is above Earth's edge, which drives the sunrise glow.
        float sunAngle = std::acos(std::clamp(-dot(axisZ, v.sun), -1.0f, 1.0f)), earthAngle = std::asin(1 / length(v.eye));
        halo.fp.set("_Params", { 0, 0, 1, 0.608f });                     // BLACK FADE
        halo.fp.set("_AtmFactor", { look.hazeSky });
        halo.fp.set("_AsahiIndicator", { std::clamp((sunAngle - earthAngle) * 180 / Pi, look.sunriseStart, look.sunriseEnd) });
        // The 0.6 makes the sunrise glow reach further round Earth's edge, as in a video of shot 1 on a PS3.
        halo.fp.set("_Asahi", { look.sunriseU * 0.6f, look.sunriseV, look.sunriseStart, look.sunriseEnd });
        halo.set("_AtmSpaceIv", spaceIv.texture, smooth);
        halo.set("preexpose_ExposeTex1", expose1, repeat);
        halo.set("preexpose_ExposeTex0", expose0, repeat);
        halo.apply(cmd, pass);
        ring.draw(pass);
    }

    void drawStars(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const View& v, Mat4 sky)
    {
        sky[2] = { 0, 0, 0, 0 };   // depth is not used
        stars.set("_CopyTex", starWidth > 1 ? wideStars : litStars, repeat);
        stars.set("preexpose_Noise", noise, nearest);
        // In this world Earth stands still and the sun goes round, so the stars turn with the sun.
        float c = 1, s = 0, r = std::hypot(v.sun.x, v.sun.y);
        if (r > 1e-6f) { c = v.sun.x / r; s = v.sun.y / r; }
        auto turn = [&](Vec3 a) { return Vec3{ c * a.x - s * a.y, s * a.x + c * a.y, a.z }; };
        for (int i = 0; i < 6; i++)
        {
            Face f = cubeFace(i);
            Vec3 right = turn(f.right), down = turn(f.down), center = turn(f.center);
            Mat4 place = { { { right.x, -down.x, 0, center.x }, { right.y, -down.y, 0, center.y }, { right.z, -down.z, 0, center.z }, { 0, 0, 0, 1 } } };
            stars.vp.set("_ModelviewProjection", multiply(sky, place));
            stars.apply(cmd, pass);
            starFace.draw(pass);
        }
    }

    // Light left after crossing the atmosphere along a whole ray that passes Earth's centre at a distance r.
    Vec3 transmittancePast(float r) const
    {
        using namespace atmosphere;
        if (r >= Top) return { 1, 1, 1 };
        float half = std::sqrt(Top * Top - r * r);
        return exp(beta() * -opticalDepth({ -half, r, 0 }, { half, r, 0 }, 64));
    }

    // Turns the scene into a picture with colours from 0 to 1.
    void toneMap(SDL_GPUCommandBuffer* cmd, float light)
    {
        SDL_GPUColorTargetInfo screen{};
        screen.texture = toned;
        screen.load_op = SDL_GPU_LOADOP_DONT_CARE;
        screen.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &screen, 1, nullptr);
        tone.fp.set("params", { exposure.value * light, look.whiteLevel });
        tone.set("hdr", hdrColour, nearest);
        tone.apply(cmd, pass);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    // Sets up the moon and returns whether it can be in the picture.
    bool placeMoon(const View& v, Mat4 sky)
    {
        if (!showMoon) return false;
        const float Radius = 0.2725f;   // of Earth's
        Vec3 away = v.moon - v.eye;
        float distance = length(away), size = Radius / distance * moonSize;
        Vec3 d = away * (1 / distance);

        const float centre[4] = { d.x, d.y, d.z, 1 };
        float clip[4] = {};
        for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) clip[i] += sky[i][k] * centre[k];
        if (clip[3] <= 0 || std::fabs(clip[0]) > clip[3] * 1.05f || std::fabs(clip[1]) > clip[3] * 1.05f) return false;

        sky[2] = sky[3];
        for (float& x : sky[2]) x *= 0.999999f;   // behind Earth, as for the sun
        // The same side always faces Earth.
        Vec3 x = normalize(v.moon) * -1, y = normalize(cross({ 0, 0, 1 }, x)), z = cross(x, y);
        Mat4 turn = { { { x.x, y.x, z.x, 0 }, { x.y, y.y, z.y, 0 }, { x.z, y.z, z.z, 0 }, { 0, 0, 0, 1 } } };
        Mat4 place = turn;
        for (int i = 0; i < 3; i++) { for (int k = 0; k < 3; k++) place[i][k] *= size; place[i][3] = centre[i]; }
        moon.vp.set("_MPM", multiply(sky, place));
        moon.vp.set("_MIT", turn);
        moon.vp.set("_Light", v.sun);
        moon.vp.set("_Brightness", { 1.00006f });              // MOON BRIGHT
        // The moon fades where the sky's blue nears twice this. Sony's value is not in earth.qrc.
        moon.fp.set("_Atm", { 0.5f });
        moon.fp.set("_Scale", { 1.0f / width, -1.0f / height });   // the shader counts rows from the bottom; the sampler repeats
        moon.fp.set("_HDRParams", { exposure.value, 1 / (look.whiteLevel * look.whiteLevel), 0, 0 });
        moon.set("_Screen", toned, nearest);
        moon.set("_Tex", moonMap, surface);
        moon.set("preexpose_ExposeTex1", expose1, repeat);
        moon.set("preexpose_ExposeTex0", expose0, repeat);
        return true;
    }

    void drawSun(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, View v, Mat4 sky)
    {
        if (dot(v.disc, v.disc) > 0) v.sun = v.disc;
        sky[2] = sky[3];
        for (float& x : sky[2]) x *= 0.999999f;   // just in front of the far plane, so behind Earth
        Vec3 right = normalize(cross(v.sun, std::fabs(v.sun.z) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 })), up = cross(right, v.sun);
        bool pastEarth = dot(axisZ, v.sun) < 0;

        const bool headset = v.edges[1] != v.edges[0];
        if (headset && !smallDisc) makeSmallSun();
        const float size = SunRadius * (headset ? DiscRoom : 1);
        Vec3 r = right * size, u = up * size, c = v.eye + v.sun;
        Mat4 place = { { { r.x, u.x, 0, v.sun.x }, { r.y, u.y, 0, v.sun.y }, { r.z, u.z, 0, v.sun.z }, { 0, 0, 0, 1 } } };
        sunDisc.vp.set("_MPM", multiply(sky, place));
        place[0][3] = c.x; place[1][3] = c.y; place[2][3] = c.z;
        sunDisc.vp.set("_QuadTransform", place);
        sunDisc.vp.set("_CamPos", v.eye);
        sunDisc.fp.set("_CamPos", v.eye);
        sunDisc.fp.set("_AtmRad", { atmosphere::Top });
        sunDisc.fp.set("_HorizAttn", pastEarth ? transmittancePast(1.002f) : Vec3{ 1, 1, 1 });
        // The PS3 undid the tone mapping of the picture behind the sun and added to it. Here the sun is simply
        // blended in before tone mapping, so it gets a black picture.
        sunDisc.fp.set("_ScreenSize", { 1, 1 });
        sunDisc.fp.set("_HDRParams", { 1, 1, 0, 0 });
        sunDisc.set("_Tex", headset ? smallDisc : disc, smooth);
        sunDisc.set("_Screen", black, smooth);
        sunDisc.set("preexpose_ExposeTex1", expose1, repeat);
        sunDisc.set("preexpose_ExposeTex0", expose0, repeat);
        sunDisc.apply(cmd, pass);
        square.draw(pass);
    }
};

// ---- program ----

const View SonyViews[10] = {   // earth/camera/views.txt
    { { 1.44094f, -0.775129f, 0.101691f }, { 0.627144f, -0.277511f, -0.198493f }, { -0.556286f, -0.816485f, 0.15459f }, {} },
    { { 0.204872f, -0.96446f, 0.494347f }, { 0.806419f, -0.165906f, 0.473106f }, { 0.773099f, -0.575264f, 0.26719f }, {} },
    { { 0.967873f, -0.507445f, -0.447211f }, { 0.634513f, -0.277953f, 0.467232f }, { 0.176141f, 0.968005f, -0.178722f }, {} },
    { { 1.26552f, 4.10793f, 0.571134f }, { 1.2334f, 3.12243f, 0.404542f }, { 0.571038f, -0.154891f, 0.806179f }, {} },
    { { 0.888353f, -0.59669f, 0.779265f }, { 0.422026f, 0.195101f, 0.384795f }, { 0.839021f, 0.254573f, -0.480871f }, {} },
    { { 1.95592f, -0.45782f, -1.00303f }, { 1.22599f, -0.275096f, -0.344386f }, { 0.649864f, -0.113123f, 0.751585f }, {} },
    { { 0.578377f, 0.734258f, -0.668724f }, { 0.628489f, 0.522955f, 0.307411f }, { 0.975077f, 0.221859f, -0.00203224f }, {} },
    { { 0.198949f, 0.705864f, 1.97533f }, { 0.148534f, 0.435372f, 1.01393f }, { 0.998562f, 0.00393033f, -0.053469f }, {} },
    { { -1.02189f, 0.766253f, 0.500611f }, { -0.0315643f, 0.716997f, 0.630304f }, { -0.0491416f, 0.749687f, 0.659966f }, {} },
    { { 2.56622f, -0.91969f, -3.64661f }, { 2.03882f, -0.725666f, -2.81944f }, { 0.394096f, 0.918369f, 0.0358585f }, {} },
};

// Sony's world has north along +y, and its axes go through the middles of the cube's faces. Checked against a video of
// shot 0a on a PS3, where every cloud matches.
Vec3 fromSony(Vec3 a)
{
    const float r = std::sqrt(0.5f);
    return { r * (a.z - a.x), r * (a.z + a.x), a.y };
}

View fromSony(View v)
{
    for (Vec3* a : { &v.eye, &v.center, &v.up, &v.sun }) *a = fromSony(*a);
    return v;
}

// One of Sony's camera paths, as written by prepare_camera.ps1
struct CameraPath
{
    struct Key { float time; Vec3 eye, center, up; float fovy; };
    std::vector<Key> keys;
    Vec3 sun{ 1, 0, 0 };
    bool sunFollows = false;   // the sun keeps an angle to the camera, measured around the y axis
    float sunAngle = 0;        // degrees
    float speed = 1;
    Look look;

    void load(const std::string& text)
    {
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line))
        {
            std::replace(line.begin(), line.end(), '=', ' ');
            std::istringstream in(line);
            std::string word;
            in >> word;
            if (word == "time")
            {
                Key k{ 0, {}, {}, {}, 42.5f };
                std::string eye, center, up;
                in >> k.time >> eye >> k.eye.x >> k.eye.y >> k.eye.z >> center >> k.center.x >> k.center.y >> k.center.z
                   >> up >> k.up.x >> k.up.y >> k.up.z;
                if (!in || eye != "eye" || center != "center" || up != "up") throw std::runtime_error("bad camera path: " + line);
                if (in >> word && word == "fovy" && !(in >> k.fovy)) throw std::runtime_error("bad camera path: " + line);
                if (!keys.empty() && k.time <= keys.back().time) throw std::runtime_error("camera path goes back in time: " + line);
                keys.push_back(k);
            }
            else if (word == "sun") in >> sun.x >> sun.y >> sun.z;
            else if (word == "anim_speed") in >> speed;
            else if (word == "look")
            {
                float value = 0;
                if (!(in >> word >> value)) throw std::runtime_error("bad camera path: " + line);
                look.set(word, value);
            }
            else if (word == "sun_follows") { in >> sunAngle; sunFollows = true; }
        }
        if (keys.size() < 2 || speed <= 0) throw std::runtime_error("bad camera path");
        sun = normalize(sun);
    }

    float length() const { return keys.back().time; }

    // A smooth curve through all the keys. How Sony's program joined them is not known.
    View at(float time) const
    {
        time = std::clamp(time, keys.front().time, keys.back().time);
        size_t i = 0;
        while (i + 2 < keys.size() && time >= keys[i + 1].time) i++;
        const Key &a = keys[i], &b = keys[i + 1], &before = keys[i ? i - 1 : 0], &after = keys[std::min(i + 2, keys.size() - 1)];
        float d = b.time - a.time, t = (time - a.time) / d, t2 = t * t, t3 = t2 * t;
        auto curve = [&](auto p, auto q, auto r, auto s)
        {
            auto from = (r - p) * (d / (b.time - before.time)), to = (s - q) * (d / (after.time - a.time));
            return q * (2 * t3 - 3 * t2 + 1) + from * (t3 - 2 * t2 + t) + r * (3 * t2 - 2 * t3) + to * (t3 - t2);
        };
        View v;
        v.eye = curve(before.eye, a.eye, b.eye, after.eye);
        v.center = curve(before.center, a.center, b.center, after.center);
        v.up = normalize(curve(before.up, a.up, b.up, after.up));
        v.fovy = curve(before.fovy, a.fovy, b.fovy, after.fovy);
        v.sun = sun;
        if (sunFollows)
        {
            float a = std::atan2(v.eye.x, v.eye.z) + sunAngle * Pi / 180, r = std::hypot(sun.x, sun.z);
            v.sun = { r * std::sin(a), sun.y, r * std::cos(a) };
        }
        return fromSony(v);
    }
};

// The camera while the user moves it. It starts as the picture that is on screen, whatever way up that is.
struct FreeCamera
{
    View view;
    float sunLon = 0, sunLat = 0;

    void start(const View& now)
    {
        view = now;
        // Look at the point in front that is nearest to the middle of the Earth, so that zooming keeps it in the middle.
        const Vec3 ahead = normalize(view.center - view.eye);
        view.center = view.eye + ahead * std::max(0.1f, -dot(view.eye, ahead));
        level();
        const Vec3 sun = normalize(view.sun);
        sunLon = std::atan2(sun.y, sun.x) * 180 / Pi;
        sunLat = std::asin(std::clamp(sun.z, -1.0f, 1.0f)) * 180 / Pi;
    }

    // Moves the camera around the Earth, so that the ground follows the mouse.
    void drag(float x, float y)
    {
        const Vec3 out = normalize(view.eye), ahead = normalize(view.center - view.eye), right = cross(ahead, view.up);
        // Which way along the ground is right and up on screen, also when the camera looks at the horizon
        const auto along = [&](Vec3 way) { const Vec3 v = way + ahead * dot(way, out); return v - out * dot(v, out); };
        const float speed = 86 * std::min(1.5f, length(view.eye) - 1) * view.fovy / 42.5f * Pi / 180;
        const Vec3 way = (along(view.up) * y - along(right) * x) * speed;
        const float angle = length(way);
        if (!(angle > 1e-7f)) return;
        const Vec3 axis = normalize(cross(out, way));
        for (Vec3* v : { &view.eye, &view.center, &view.up })
            *v = *v * std::cos(angle) + cross(axis, *v) * std::sin(angle) + axis * (dot(axis, *v) * (1 - std::cos(angle)));
        level();
    }

    void zoom(float factor)   // of the height above the ground
    {
        const float height = length(view.eye) - 1;
        view.eye = normalize(view.eye) * (1 + std::clamp(height * factor, std::min(0.05f, height), std::max(9.0f, height)));
        level();
    }

    void dragSun(float x, float y, float moon)
    {
        const float way = view.up.z < 0 ? -1.0f : 1.0f, most = std::max(23.4f, std::abs(sunLat));
        sunLon += x * 216 * way;
        sunLat = std::clamp(sunLat - y * 72 * way, -most, most);
        view.sun = fromLonLat(sunLon, sunLat);
        view.moon = moonPosition(view.sun, moon);
    }

private:
    void level()   // up at a right angle to where the camera looks
    {
        const Vec3 ahead = normalize(view.center - view.eye);
        view.up = normalize(view.up - ahead * dot(view.up, ahead));
    }
};

struct State
{
    enum Mode { Free, Path, Show } mode = Free;
    CameraPath path;
    int shot = 0;       // of the show
    bool shots = false; // the show was on last, so that it can go on after the free camera
    float time = 0;     // on the path
    float lon = 20, lat = 15, distance = 3.6f, sunLon = 60, sunLat = 8;
    float moon = 115;   // degrees east of the sun: 0 is new, 180 is full
    int sony = -1;
    bool spin = true;
    FreeCamera camera;  // for Free after something else, which stands still until the user moves it
    bool still = false; // that one is in use; otherwise lon, lat and so on are
    Look kept;          // of what was on before it
    Mode before = Free; // what that was, and which of Sony's views
    int sonyBefore = -1;
    int leftShot = 0;   // where the show was when the flight began
    float leftTime = 0;
    Uint32 shuffle = 0; // what the shots are shuffled with, or 0 for Sony's order

    View view() const
    {
        if (mode != Free)
        {
            View v = path.at(time);
            v.moon = moonPosition(v.sun, moon);
            return v;
        }
        if (still) return camera.view;
        View v;
        if (sony >= 0) v = fromSony(SonyViews[sony]);
        else v = { fromLonLat(lon, lat) * distance, { 0, 0, 0 }, { 0, 0, 1 }, {} };
        v.sun = sony >= 0 ? normalize(fromSony(Vec3{ 0.988368f, 0, 0.152079f })) : fromLonLat(sunLon, sunLat);
        v.moon = moonPosition(v.sun, moon);
        return v;
    }

    // The show is made of Sony's presets: 0, 0a, 0b, 1, 1a and so on to 9b.
    static constexpr int Shots = 30;
    static std::string shotName(int i) { return std::to_string(i / 3) + std::string(i % 3 ? 1 : 0, char('a' + i % 3 - 1)); }

    static std::array<int, Shots> order(Uint32 shuffle)
    {
        std::array<int, Shots> o;
        for (int i = 0; i < Shots; i++) o[i] = i;
        Uint64 random = shuffle;
        for (int i = Shots - 1; shuffle && i > 0; i--) std::swap(o[i], o[SDL_rand_r(&random, i + 1)]);
        return o;
    }
    // A new order that starts with this shot, or with any other one.
    static Uint32 reshuffle(int shot, bool same)
    {
        for (;;)
        {
            const Uint32 s = SDL_rand_bits();
            if (s && (order(s)[0] == shot) == same) return s;
        }
    }
    // The shot that many steps after this one, or before it. Shuffled ones all come once, and then in another order.
    static int after(int shot, int steps, Uint32& shuffle)
    {
        if (!shuffle) return ((shot + steps) % Shots + Shots) % Shots;
        for (; steps != 0; steps -= steps > 0 ? 1 : -1)
        {
            const auto o = order(shuffle);
            const int at = int(std::find(o.begin(), o.end(), shot) - o.begin());
            if (steps > 0 && at == Shots - 1) { shuffle = reshuffle(shot, false); shot = order(shuffle)[0]; }
            else shot = o[(at + (steps > 0 ? 1 : Shots - 1)) % Shots];
        }
        return shot;
    }
    // Does not change what is on now: that counts as the first of the new order.
    void setRandom(bool on) { if (on != (shuffle != 0)) shuffle = on ? reshuffle(shot, true) : 0; }

    // What is on screen, for the debug title.
    std::string scene() const
    {
        if (mode == Show) return "Shot " + shotName(shot);
        if (mode == Path) return "Continuous 3 minute flight";
        return sony >= 0 ? "View " + std::to_string(sony) : "Drag view";
    }

    void play(Mode m, int which = 0)
    {
        mode = m;
        shots = m == Show;
        still = false;
        time = 0;
        if (m != Path) shot = which % Shots;
        path = {};
        if (m != Free) path.load(readFile(root + "camera/" + (m == Path ? "main" : shotName(shot)) + ".path"));
    }

    // The show from its beginning
    void start()
    {
        if (shuffle) shuffle = reshuffle(shots ? shot : -1, false);   // any shot, but not the one that is on
        play(Show, order(shuffle)[0]);
    }

    // The next shot, also from the free camera; the first one if the show was not on.
    void next() { if (shots) play(Show, after(shot, 1, shuffle)); else start(); }

    bool shotLooks = true;   // or the main look for everything
    Look look() const { return !shotLooks ? Look{} : mode != Free ? path.look : still ? kept : Look{}; }

    // Between shots of the show the picture is black. In videos from a PS3 a shot is black for about the first and last
    // second of its path, and fades in or out in the second next to that. Shots that play slowly fade slowly.
    float fade() const { return mode == Show ? std::clamp(std::min(time, path.length() - time) - 1, 0.0f, 1.0f) : 1; }

    void showView(int view) { mode = Free; sony = view; still = false; }

    // The free camera is on. Only then do dragging, pinching and the sticks in VR do anything.
    bool isFree() const { return mode == Free && sony < 0; }

    // The free camera, from the picture that is on screen
    void goFree()
    {
        if (isFree()) return;
        camera.start(view());
        kept = look();
        before = mode;
        sonyBefore = sony;
        mode = Free;
        sony = -1;
        still = true;
    }

    // Back to what was on before that, which goes on from where it was
    void leaveFree()
    {
        if (!still) return;
        mode = before;
        sony = sonyBefore;
        still = false;
    }

    // The flight, or back to where the show was before it
    void flight()
    {
        if (mode == Path)
        {
            const float at = leftTime;
            play(Show, leftShot);
            time = at;
            return;
        }
        const Mode was = still ? before : mode;
        if (was != Path) { leftShot = was == Show ? shot : order(shuffle)[0]; leftTime = was == Show ? time : 0; }
        play(Path);
    }

    // These are in parts of the picture's height. narrow: move less when the picture shows only a small angle.
    void drag(float x, float y, bool narrow = true)
    {
        goFree();
        if (still)
        {
            const float less = narrow ? 1 : 42.5f / camera.view.fovy;
            return camera.drag(x * less, y * less);
        }
        const float speed = 86 * std::min(1.5f, distance - 1);
        lon -= x * speed;
        lat = std::clamp(lat + y * speed, -89.0f, 89.0f);
    }
    void dragSun(float x, float y)
    {
        if (mode != Free || (x == 0 && y == 0)) return;
        goFree();
        if (still) return camera.dragSun(x, y, moon);
        sunLon += x * 216;
        sunLat = std::clamp(sunLat - y * 72, -23.4f, 23.4f);
    }
    void zoom(float factor)
    {
        if (mode != Free || factor == 1) return;
        goFree();
        if (still) camera.zoom(factor);
        else distance = 1 + std::clamp((distance - 1) * factor, 0.05f, 9.0f);
    }

    // Moves everything on. Returns true when the picture cuts to a new place.
    bool advance(float seconds)
    {
        if (!spin || still) return false;
        if (mode == Free)
        {
            lon += seconds * 1.5f;
            sunLon -= seconds * 3;
            moon += seconds * 3 / 29.53f;
            return false;
        }
        time += seconds * path.speed;
        if (time < path.length()) return false;
        if (mode == Show) next(); else play(mode);
        return true;
    }
};

void saveScreenshot(Gpu& gpu, SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture, const std::string& path, int w, int h)
{
    SDL_GPUTransferBuffer* transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, w * h * 4);
    gpu.transfers.push_back(transfer);
    SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion from{};
    from.texture = texture;
    from.w = w; from.h = h; from.d = 1;
    SDL_GPUTextureTransferInfo to{};
    to.transfer_buffer = transfer;
    SDL_DownloadFromGPUTexture(pass, &from, &to);
    SDL_EndGPUCopyPass(pass);
    SDL_GPUFence* fence = check(SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    bool done = SDL_WaitForGPUFences(gpu.device, true, &fence, 1);
    SDL_ReleaseGPUFence(gpu.device, fence);
    check(done);
    void* pixels = check(SDL_MapGPUTransferBuffer(gpu.device, transfer, false));
    SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
    if (!s || !SDL_SavePNG(s, path.c_str())) throw std::runtime_error(std::string("cannot save screenshot: ") + SDL_GetError());
    SDL_DestroySurface(s);
    SDL_UnmapGPUTransferBuffer(gpu.device, transfer);
}

#include "headset.h"

// ---- first start: Sony's files ----
//
// The program comes without them. The first time it runs, setup/setup.ps1 makes them from the user's own earth.qrc.

bool exists(const std::string& path) { return SDL_GetPathInfo(path.c_str(), nullptr); }

#ifdef _WIN32
// Finds earth.qrc from something the user chose or dropped: the file itself, or a folder that has it, such as the ones of
// an unpacked firmware or of the emulator RPCS3. Returns nothing, and says why in problem, if it is not there.
std::string findQrc(std::string path, std::string& problem)
{
    while (path.size() > 3 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path.c_str(), &info)) { problem = "That file or folder cannot be opened."; return ""; }
    if (info.type == SDL_PATHTYPE_DIRECTORY)
    {
        for (const char* folder : { "", "qgl/", "resource/qgl/", "vsh/resource/qgl/", "dev_flash/vsh/resource/qgl/", "portable/dev_flash/vsh/resource/qgl/" })
        {
            const std::string file = path + "/" + folder + "earth.qrc";
            if (exists(file)) return file;
        }
        problem = "There is no earth.qrc in that folder.";
        return "";
    }
    char start[4] = {};
    if (SDL_IOStream* file = SDL_IOFromFile(path.c_str(), "rb"))
    {
        SDL_ReadIO(file, start, sizeof start);
        SDL_CloseIO(file);
    }
    if (std::memcmp(start, "QRC", 3) == 0) return path;
    problem = std::memcmp(start, "SCEU", 4) == 0 ? "Install that update in RPCS3 first." : "That file is not earth.qrc.";
    return "";
}

// The window that asks for earth.qrc, and then shows how far setup.ps1 is.
struct SetupWindow
{
    static constexpr int W = 720, H = 300;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    Uint32 chosen = SDL_RegisterEvents(1);   // sent when a file or folder dialog closes; data1 is the path, if any

    SetupWindow() { check(SDL_CreateWindowAndRenderer(AppName, W, H, 0, &window, &renderer)); }
    ~SetupWindow() { SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); }
    SetupWindow(const SetupWindow&) = delete;
    SetupWindow& operator=(const SetupWindow&) = delete;

    void clear()
    {
        SDL_SetRenderScale(renderer, 1, 1);
        SDL_SetRenderDrawColor(renderer, 8, 12, 24, 255);
        SDL_RenderClear(renderer);
    }
    void print(float x, float y, const std::string& text, bool warning = false)   // letters are 16 pixels wide
    {
        SDL_SetRenderScale(renderer, 2, 2);
        if (warning) SDL_SetRenderDrawColor(renderer, 255, 200, 90, 255);
        else SDL_SetRenderDrawColor(renderer, 220, 230, 245, 255);
        SDL_RenderDebugText(renderer, x / 2, y / 2, text.c_str());
        SDL_SetRenderScale(renderer, 1, 1);
    }

    // The system may call this from another thread.
    static void SDLCALL dialogClosed(void* self, const char* const* files, int)
    {
        SDL_Event e{};
        e.type = static_cast<SetupWindow*>(self)->chosen;
        e.user.data1 = files && files[0] ? SDL_strdup(files[0]) : nullptr;
        if (!SDL_PushEvent(&e)) SDL_free(e.user.data1);
    }

    // Asks for earth.qrc until there is one. Returns nothing if the user quits.
    std::string ask(std::string problem)
    {
        const char* labels[] = { "Choose file", "Choose folder", "Quit" };
        const SDL_FRect buttons[] = { { 32, 232, 208, 40 }, { 256, 232, 240, 40 }, { 592, 232, 96, 40 } };
        int selected = 0;
        bool waiting = false;   // for a dialog
        for (;;)
        {
            int pressed = -1;
            std::string path;
            SDL_Event e;
            while (SDL_PollEvent(&e))
            {
                if (e.type == SDL_EVENT_QUIT) return "";
                if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) path = e.drop.data;
                if (e.type == chosen)
                {
                    waiting = false;
                    if (e.user.data1) path = static_cast<const char*>(e.user.data1);
                    SDL_free(e.user.data1);
                }
                if (waiting) continue;
                if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                {
                    const bool click = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    const SDL_FPoint at = click ? SDL_FPoint{ e.button.x, e.button.y } : SDL_FPoint{ e.motion.x, e.motion.y };
                    for (int i = 0; i < 3; i++)
                        if (SDL_PointInRectFloat(&at, &buttons[i])) { selected = i; if (click && e.button.button == SDL_BUTTON_LEFT) pressed = i; }
                }
                else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
                {
                    if (e.key.key == SDLK_ESCAPE) return "";
                    if (e.key.key == SDLK_RIGHT || e.key.key == SDLK_TAB) selected = (selected + 1) % 3;
                    if (e.key.key == SDLK_LEFT) selected = (selected + 2) % 3;
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) pressed = selected;
                }
            }
            if (!path.empty())
            {
                const std::string file = findQrc(path, problem);
                if (!file.empty()) return file;
            }
            if (pressed == 2) return "";
            if (pressed >= 0)
            {
                static const SDL_DialogFileFilter filters[] = { { "earth.qrc", "qrc" }, { "All files", "*" } };
                waiting = true;
                if (pressed == 0) SDL_ShowOpenFileDialog(dialogClosed, this, window, filters, 2, nullptr, false);
                else SDL_ShowOpenFolderDialog(dialogClosed, this, window, nullptr, false);
            }

            clear();
            print(32, 28, "This program needs the file earth.qrc");
            print(32, 52, "from your own PS3 firmware.");
            print(32, 92, "Drop it here, or drop your RPCS3 folder");
            print(32, 116, "or an unpacked dev_flash folder.");
            print(32, 164, problem, true);
            for (int i = 0; i < 3; i++)
            {
                if (i == selected) SDL_SetRenderDrawColor(renderer, 40, 90, 170, 255);
                else SDL_SetRenderDrawColor(renderer, 30, 42, 70, 255);
                SDL_RenderFillRect(renderer, &buttons[i]);
                print(buttons[i].x + 16, buttons[i].y + 12, labels[i]);
            }
            SDL_RenderPresent(renderer);
            SDL_Delay(15);
        }
    }

    void showStep(const std::string& step)
    {
        clear();
        print(32, 40, "Preparing the files from your earth.qrc.");
        print(32, 68, "This is only needed the first time.");
        print(32, 124, "Step " + step + std::string(SDL_GetTicks() / 500 % 4, '.'));
        SDL_RenderPresent(renderer);
    }
};

// Runs setup.ps1. Returns false if the user closes the window, or progress returns false, and throws if it fails.
bool runSetup(const std::string& base, const std::string& qrc, SetupWindow* window, const std::function<bool(const std::string&)>& progress = {})
{
    const char* windows = SDL_getenv("SystemRoot");
    const std::string shell = std::string(windows ? windows : "C:\\Windows") + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    const std::string script = base + "setup\\setup.ps1", data = root.substr(0, root.size() - 1);
    const char* args[] = { shell.c_str(), "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script.c_str(),
                           "-Qrc", qrc.c_str(), "-Data", data.c_str(), nullptr };
    SDL_Environment* environment = check(SDL_CreateEnvironment(true));
    SDL_UnsetEnvironmentVariable(environment, "PSModulePath");   // a newer PowerShell sets it to modules that this one cannot use
    SDL_PropertiesID options = SDL_CreateProperties();
    SDL_SetPointerProperty(options, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
    SDL_SetPointerProperty(options, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment);
    SDL_SetNumberProperty(options, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(options, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(options);
    const std::string startError = process ? "" : SDL_GetError();
    SDL_DestroyProperties(options);
    SDL_DestroyEnvironment(environment);
    if (!process) throw std::runtime_error("Cannot start PowerShell to prepare the files: " + startError);

    std::string text, step = "starting", error, last;
    int code = 0;
    bool closed = false;
    for (bool running = true; running && !closed;)
    {
        running = !SDL_WaitProcess(process, false, &code);   // before reading, so that the last lines are read too
        char part[1024];
        while (size_t n = SDL_ReadIO(SDL_GetProcessOutput(process), part, sizeof part)) text.append(part, n);
        for (size_t end; (end = text.find('\n')) != std::string::npos; text.erase(0, end + 1))
        {
            std::string line = text.substr(0, end);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("STEP ", 0) == 0) step = line.substr(5);
            else if (line.rfind("ERROR ", 0) == 0) error = line.substr(6);
            else if (!line.empty()) last = line;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e)) if (e.type == SDL_EVENT_QUIT) closed = true;
        if (window) window->showStep(step);
        if (progress && !progress(step)) closed = true;
        SDL_Delay(30);
    }
    if (closed) SDL_KillProcess(process, true);
    SDL_DestroyProcess(process);
    if (closed) return false;
    if (code != 0 || !exists(root + "camera/main.path"))
        throw std::runtime_error("The files could not be prepared.\n\n" + (!error.empty() ? error : !last.empty() ? last : "PowerShell stopped without a message."));
    return true;
}
#endif

// Makes Sony's files if they are not there yet. given is a file or folder that was dropped on the program, or empty.
// Without a window it never asks. Returns false if the user quits.
bool prepareData(const std::string& given, bool showWindow)
{
    if (exists(root + "camera/main.path")) return true;   // setup.ps1 copies this one last
    const std::string base = SDL_GetBasePath();
#ifdef _WIN32
    if (!exists(base + "setup/setup.ps1")) throw std::runtime_error("The setup folder is missing. Unpack the whole zip into one folder and start the program there.");
    std::string problem, ignored;
    std::string qrc = given.empty() ? "" : findQrc(given, problem);
    if (qrc.empty() && given.empty()) qrc = findQrc(base, ignored);   // earth.qrc or dev_flash next to the program
    if (!showWindow)
    {
        if (qrc.empty()) throw std::runtime_error("earth.qrc from your own PS3 firmware is needed. Copy it into " + base);
        return runSetup(base, qrc, nullptr);
    }
    SetupWindow window;
    for (;;)
    {
        if (qrc.empty()) qrc = window.ask(problem);
        if (qrc.empty()) return false;
        try
        {
            if (!runSetup(base, qrc, &window)) return false;
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            return true;
        }
        catch (const std::exception& e) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, AppName, e.what(), window.window); }
        qrc.clear();   // and ask for another one
        problem.clear();
    }
#else
    (void)given;
    (void)showWindow;
    throw std::runtime_error("The files from the PS3 are missing. They can only be prepared on Windows.");
#endif
}

// Gets the window ready for drawing. An Android app that starts or comes back while the device goes to sleep has none to draw on
// yet, so this waits for it. SDL_PumpEvents does not return while the app is in the background, so that time does not count.
void claimWindow(Gpu& gpu, SDL_Window* window)
{
    for ([[maybe_unused]] int tries = 0; !SDL_ClaimWindowForGPUDevice(gpu.device, window); tries++)
    {
#ifdef SDL_PLATFORM_ANDROID
        if (tries < 100) { SDL_Delay(50); SDL_PumpEvents(); continue; }
#endif
        check(false);
    }
}

// Lets go of the window while an Android app is in the background, because the system takes it away then. Going on with it
// afterwards, as SDL would, fails on some phones, and so does taking it away in the middle of a picture. So EarthActivity
// calls stopDrawing first, which waits until the window is free. After that SDL_PollEvent waits until the app is back.
// The events for this are never in the queue: SDL only passes them to watchers, from inside SDL_PollEvent.
struct Background
{
    static inline std::atomic<bool> drawing{ false }, stop{ false };
    static inline SDL_Semaphore* stopped = SDL_CreateSemaphore(0);
    static void stopDrawing()   // on Android's own thread
    {
        if (!drawing) return;
        while (SDL_TryWaitSemaphore(stopped)) {}
        stop = true;
        SDL_WaitSemaphoreTimeout(stopped, 1500);   // the system does not like to wait for long
    }

    Gpu& gpu;
    SDL_Window* window;
    Touch& touch;
    bool away = false, released = false;

    Background(Gpu& g, SDL_Window* w, Touch& t) : gpu(g), window(w), touch(t) { check(SDL_AddEventWatch(watch, this)); drawing = true; }
    ~Background() { SDL_RemoveEventWatch(watch, this); release(); }
    Background(const Background&) = delete;
    Background& operator=(const Background&) = delete;

    static bool SDLCALL watch(void* self, SDL_Event* e)
    {
        Background& b = *static_cast<Background*>(self);
        if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND)
        {
            b.stop = false;
            b.release();
        }
        else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) b.away = false;
        return true;
    }

    void release()
    {
        touch.cancel();
        away = true;
        if (!released) { SDL_WaitForGPUIdle(gpu.device); SDL_ReleaseWindowFromGPUDevice(gpu.device, window); }
        released = true;
        drawing = false;
        SDL_SignalSemaphore(stopped);
    }

    // Whether the window can be drawn on. Ask after getting the events.
    bool ready()
    {
        if (stop.exchange(false)) release();
        if (away) { SDL_Delay(5); return false; }
        if (released) { claimWindow(gpu, window); if (away) { SDL_ReleaseWindowFromGPUDevice(gpu.device, window); return false; } released = false; drawing = true; }
        return true;
    }
};

#if defined(SDL_PLATFORM_ANDROID) && !defined(EARTH_VR)
extern "C" JNIEXPORT void JNICALL Java_com_bassquake_ps3earth_EarthActivity_stopDrawing(JNIEnv*, jclass) { Background::stopDrawing(); }
#endif

// Gets the next picture of the window to draw on. There is none while the window is minimized.
void nextPicture(Gpu& gpu, SDL_Window* window, SDL_GPUCommandBuffer*& cmd, SDL_GPUTexture*& target, int& w, int& h)
{
    Uint32 wide = 0, high = 0;
    target = nullptr;
    cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &target, &wide, &high))
    {
        const std::string error = SDL_GetError();
        SDL_CancelGPUCommandBuffer(cmd);
        throw std::runtime_error(error);
    }
    w = int(wide); h = int(high);
}

// For file dialogs: sends an event of the type that self points to, with the chosen path, if any, in data1.
void SDLCALL fileChosen(void* self, const char* const* files, int)
{
    SDL_Event e{};
    e.type = *static_cast<Uint32*>(self);
    e.user.data1 = files && files[0] ? SDL_strdup(files[0]) : nullptr;
    e.user.code = files ? 0 : 1;   // 1: there is no dialog
    if (!SDL_PushEvent(&e)) SDL_free(e.user.data1);
}

const char* const PackName = "ps3-earth-android.dat";
#ifdef SDL_PLATFORM_ANDROID
const char* const NoChooser = "This device has no file chooser.";
#else
const char* const NoChooser = "There is no file chooser. Drop the file here.";
#endif

#ifdef EARTH_VR
bool measuring = false;   // --measure without --eyes: log the frame rate every second
#include "vr.h"
#endif

void showSetup(Overlay& overlay, int w, int h, const std::string& problem)
{
#ifdef SDL_PLATFORM_ANDROID
    const char *copy = "2. Copy the file it saves to this device.", *choose = "3. Choose that file here.";
#else
    const char *copy = "2. Copy the file it saves to this computer.", *choose = "3. Choose that file here, or drop it on this window.";
#endif
    overlay.resize(w, h);
    overlay.lines = { AppName, "", "", "This app needs files from your own PS3 firmware.", "",
                      "1. On a Windows PC, right-click in this program and choose", "\"Save .dat file for Android/Linux/Mac/VR...\".", copy,
                      choose, "", "", problem.empty() ? "" : "!" + problem };
    overlay.setButtons({ { 0, "Choose file" } });
}

// For --check: tries every shader there is, and saves a picture of the setup screen. This needs none of Sony's files, so it
// shows on any computer whether drawing works.
void checkDrawing(Gpu& gpu, const std::string& path, int w, int h)
{
    int tried = 0;
    for (const std::string& folder : { ownRoot, root })
    {
        int count = 0;
        char** names = folder.empty() ? nullptr : SDL_GlobDirectory(folder.substr(0, folder.size() - 1).c_str(), nullptr, 0, &count);
        std::string problem;
        for (int i = 0; i < count && problem.empty(); i++)
        {
            std::string name = names[i];
            for (char& c : name) if (c == '\\') c = '/';
            if (name.rfind("shaders/", 0) != 0 || name.size() < 7 || name.compare(name.size() - 7, 7, ".layout") != 0) continue;
            if (folder == root && !ownRoot.empty() && pack::own(name)) continue;
            name.resize(name.size() - 7);   // without .layout
            const bool vertex = name.size() > 5 && name.compare(name.size() - 5, 5, ".vert") == 0;
            try { SDL_ReleaseGPUShader(gpu.device, gpu.loadShader(name, vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT).handle); tried++; }
            catch (const std::exception& e) { problem = e.what(); }
        }
        SDL_free(names);
        if (!problem.empty()) throw std::runtime_error(problem);
    }
    if (!tried) throw std::runtime_error("there are no shaders");
    const SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    Overlay overlay(gpu, format);
    showSetup(overlay, w, h, "");
    gpu.textures.push_back(gpu.createTexture(w, h, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET));
    SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
    overlay.draw(cmd, gpu.textures.back(), -1, true);
    saveScreenshot(gpu, cmd, gpu.textures.back(), path, w, h);
    SDL_Log("%d shaders work with %s", tried, SDL_GetGPUDeviceDriver(gpu.device));
}

// On a phone, headset, Mac or Linux: asks for the file that the Windows version saves, until there is one. False if the user quits.
bool touchSetup(Gpu& gpu, SDL_Window* window, Overlay& overlay, Touch& touch, Background& background)
{
    if (exists(root + pack::LastFile)) return true;
    std::string problem;
    std::vector<std::string> places = { std::string(SDL_GetBasePath()) + PackName };
#ifdef SDL_PLATFORM_ANDROID
    places.clear();
    if (const char* folder = SDL_GetAndroidExternalStoragePath()) places.push_back(std::string(folder) + "/" + PackName);   // copied there over USB
#endif
    auto take = [&](const std::string& path)
    {
        try { pack::unpack(path, root); return true; }
        catch (const std::exception& e) { problem = e.what(); return false; }
    };
    for (const std::string& path : places) if (exists(path) && take(path)) return true;

    static Uint32 chosen = SDL_RegisterEvents(1);
    bool waiting = false;
    for (;;)
    {
        touch.begin();
        std::string path;
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) return false;
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) path = e.drop.data;
            if (e.type == chosen)
            {
                waiting = false;
                if (e.user.data1) path = static_cast<const char*>(e.user.data1);
                else if (e.user.code) problem = NoChooser;
                SDL_free(e.user.data1);
            }
            touch.handle(e, window, overlay);
        }
        if (!path.empty() && take(path)) return true;
        if (touch.tapped == 0 && !waiting)
        {
            waiting = true;
            problem.clear();
            SDL_ShowOpenFileDialog(fileChosen, &chosen, window, nullptr, 0, nullptr, false);
        }
        if (!background.ready()) continue;
        SDL_GPUCommandBuffer* cmd;
        SDL_GPUTexture* target;
        int w, h;
        nextPicture(gpu, window, cmd, target, w, h);
        if (target)
        {
            showSetup(overlay, w, h, problem);
            overlay.draw(cmd, target, touch.pressed, true);
        }
        check(SDL_SubmitGPUCommandBuffer(cmd));
        if (!target) SDL_Delay(10);
    }
}

int run(int argc, char** argv)
{
    State state;
    State::Mode start = State::Free;   // what to play first, and from which shot
    bool freeFirst = false;            // start in the free camera instead of the show
    int firstShot = -1;                // or the first of the order
    bool random = false;               // the shots in a random order
    std::string screenshot, driver, given, packTo, checkTo;
    bool fromDat = false;       // get Sony's files from the .dat file that the Windows version saves, as Mac and Linux do
    int maxHeight = 0;          // draw with at most this many lines, and enlarge that; 0 for no limit
    bool touch = false;         // the controls for phones and headsets
    [[maybe_unused]] bool drawnMenu = false;     // the menu that other systems than Windows have
    bool debug = false, info = false, glow = true, fullscreen = false, measure = false, eyes = false;
    int w = 1280, h = 720;
    float starBrightness = StarBrightness, exposure = 0, moonSize = 1;
    bool showMoon = false;   // unless one of its options is given, or the user wants it
    // For a headset; 0 or -1 for what was chosen in the app
    [[maybe_unused]] float detail = 0;       // the share of its recommended size to draw in
    [[maybe_unused]] int refresh = 0;        // its refresh rate in Hz
    [[maybe_unused]] int smoothing = -1;     // of jagged edges, from 0 to 2
    [[maybe_unused]] bool counter = false;   // whether to show the frame rate
#ifdef SDL_PLATFORM_ANDROID
    root = std::string(SDL_GetAndroidInternalStoragePath()) + "/data/";
    touch = true;
    maxHeight = 720;
#else
    root = std::string(SDL_GetBasePath()) + "data/";
    fullscreen = true;
#endif
#ifdef SDL_PLATFORM_LINUX
    fromDat = true;         // setup.ps1 needs Windows
#endif
#ifdef SDL_PLATFORM_MACOS   // nothing may change inside an app, so Sony's files go to the user's Library folder
    ownRoot = root;
    char* library = check(SDL_GetPrefPath("", "PS3 Earth Visualizer"));
    root = std::string(library) + "data/";
    SDL_free(library);
    fromDat = true;
    maxHeight = 1800;       // the sharpest screens have many more pixels than are worth drawing
    SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "1");
#endif
    std::vector<std::string> options(argv + std::min(argc, 1), argv + argc);
#ifdef SDL_PLATFORM_ANDROID
    // Set with adb shell setprop debug.ps3earth "--measure". Other apps cannot set it.
    char extra[PROP_VALUE_MAX] = {};
    __system_property_get("debug.ps3earth", extra);
    std::istringstream words(extra);
    for (std::string word; words >> word;) options.push_back(word);
#endif
    for (size_t i = 0; i < options.size(); i++)
    {
        const std::string a = options[i];
        for (const char* place : { "--free", "--lon", "--lat", "--distance", "--sun-lon", "--sun-lat", "--view" }) freeFirst |= a == place;
        auto next = [&]() -> const char* { if (++i >= options.size()) throw std::runtime_error("missing value after " + a); return options[i].c_str(); };
        if (a == "--lon") state.lon = std::stof(next());
        else if (a == "--lat") state.lat = std::stof(next());
        else if (a == "--distance") state.distance = std::stof(next());
        else if (a == "--sun-lon") state.sunLon = std::stof(next());
        else if (a == "--sun-lat") state.sunLat = std::stof(next());
        else if (a == "--moon") { state.moon = std::stof(next()); showMoon = true; }
        else if (a == "--moon-size") { moonSize = std::stof(next()); showMoon = true; }
        else if (a == "--view") state.sony = std::clamp(std::stoi(next()), 0, 9);
        else if (a == "--path") start = State::Path;
        else if (a == "--show") start = State::Show;   // as usual, but also for a screenshot
        else if (a == "--free") start = State::Free;
        else if (a == "--shot")                       // the show from this shot on, for example 7a
        {
            std::string shot = next();
            int n = 0;
            while (n < State::Shots && State::shotName(n) != shot) n++;
            if (n == State::Shots) throw std::runtime_error("there is no shot " + shot);
            start = State::Show;
            firstShot = n;
        }
        else if (a == "--random") random = true;      // the shots in a random order
        else if (a == "--main-look") state.shotLooks = false;   // instead of the look of each shot
        else if (a == "--time") state.time = std::stof(next());   // where to start on the path
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--size")                       // of the screenshot, for example 1920x1080
        {
            char x = 0;
            std::istringstream size(next());
            if (!(size >> w >> x >> h) || x != 'x' || w < 64 || h < 64 || w > 8192 || h > 8192) throw std::runtime_error("bad size");
        }
        else if (a == "--stars") starBrightness = std::stof(next());
        else if (a == "--no-bloom") glow = false;
        else if (a == "--fullscreen") fullscreen = true;   // as usual, but also with -d
        else if (a == "--window") fullscreen = false;
        else if (a == "--exposure") exposure = std::stof(next());   // instead of automatic
        else if (a == "--gpu") driver = next();       // vulkan or direct3d12
        else if (a == "--height") maxHeight = std::max(0, std::stoi(next()));
        else if (a == "--touch") touch = true;        // to try them on a PC
        else if (a == "--drawn-menu") drawnMenu = true;   // to try it on Windows
        else if (a == "--from-dat") { fromDat = true; ownRoot = std::string(SDL_GetBasePath()) + "data/"; }   // as on a Mac; with --root
        else if (a == "--check") checkTo = next();    // try the shaders, save a picture of the setup screen and quit
#ifdef EARTH_METAL
        else if (a == "--metal")                      // write a .spv file, given first, as a shader for Metal, and quit
        {
            const std::string from = next(), to = next();
            const std::string text = toMetal(readFile(from), from.find(".vert.") != std::string::npos);
            check(SDL_SaveFile(to.c_str(), text.data(), text.size()));
            return 0;
        }
#endif
        else if (a == "--pack") packTo = next();      // save the .dat file and quit
        else if (a == "--measure") measure = true;    // log how long each step of drawing takes, and quit
        else if (a == "--detail") detail = std::clamp(std::stof(next()), 0.3f, 1.5f);
        else if (a == "--refresh") refresh = std::max(0, std::stoi(next()));
        else if (a == "--fxaa") smoothing = std::clamp(std::stoi(next()), 0, 2);   // also with --eyes
        else if (a == "--fps") counter = true;
        else if (a == "--eyes") eyes = true;          // with --screenshot or --measure: what the two eyes of a headset see
        else if (a == "-d") info = true;              // the scene, frame rate and so on in the window title
        else if (a == "--debug") debug = info = true; // the same, with API checks and, where installed, validation layers
        else if (a == "--root") root = std::string(next()) + "/";   // before the camera options
        else if (!a.empty() && a[0] != '-') given = a;   // earth.qrc, or a folder that has it, dropped on the program
        else throw std::runtime_error("unknown option " + a);
    }

    if (info && std::find(options.begin(), options.end(), "--fullscreen") == options.end()) fullscreen = false;   // to see the title

    SDL_SetAppMetadata("PS3 Earth Visualizer", EARTH_VERSION, "ps3-earth");
    if (!screenshot.empty() || !packTo.empty() || !checkTo.empty() || (eyes && measure)) touch = false;
    if (touch)
    {
        if (start == State::Free) start = State::Show;
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");   // no finger is also a mouse, or the other way round
        SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    if (!checkTo.empty())
    {
        Gpu gpu;
        gpu.init(driver, debug);
        checkDrawing(gpu, checkTo, w, h);
        return 0;
    }
    bool setup = touch;         // ask for the .dat file in the window
    if (fromDat && !touch)
    {
        if (!given.empty()) pack::unpack(given, root);
        setup = !exists(root + pack::LastFile);
        if (setup && (!screenshot.empty() || !packTo.empty() || measure)) throw std::runtime_error(std::string("Give ") + PackName + " from the Windows version first.");
    }
    else if (!touch && !prepareData(given, screenshot.empty() && packTo.empty())) return 0;
    if (!packTo.empty())
    {
        pack::save(root, packTo);
        SDL_Log("saved %s", packTo.c_str());
        return 0;
    }
    if (start == State::Free && !freeFirst && screenshot.empty() && !eyes) start = State::Show;
    auto begin = [&]
    {
        if (random) state.setRandom(true);
        if (start == State::Free) return;
        const float time = state.time;
        if (start == State::Show && firstShot < 0) state.start();
        else state.play(start, std::max(0, firstShot));
        state.time = time;
    };
#ifdef EARTH_VR
    if (eyes) SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");
    else SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");   // the headset says when to stop drawing, and wants an answer
    Gpu gpu;
    headset::Extensions extensions;
    try { extensions.find(); gpu.xrExtensions = extensions.names; gpu.init(driver, debug); }
    catch (const std::exception& e) { throw std::runtime_error(std::string("This app only works in a VR headset.\n\n") + e.what()); }
    if (!eyes)
    {
        measuring = measure;
        Scene scene(gpu);
        scene.starBrightness = starBrightness;
        scene.glow = glow;
        scene.moonSize = moonSize; scene.showMoon = showMoon;
        headset::Settings given;
        given.refresh = refresh; given.scale = int(detail * 100 + 0.5f); given.smoothing = smoothing; given.counter = counter; given.moon = showMoon; given.random = random;
        headset::run(gpu, scene, state, extensions, given, begin);
        return 0;
    }
#else
    if (!setup && !eyes) begin();   // or else once the files are there
    Gpu gpu;
#endif
#ifdef EARTH_VR
#elif defined(SDL_PLATFORM_ANDROID)
    try { gpu.init(driver, debug); }
    catch (const std::exception& e) { throw std::runtime_error(std::string("This device cannot run the app: it needs a graphics chip with a good enough Vulkan driver.\n\n") + e.what()); }
#else
    gpu.init(driver, debug);
#endif
    std::string name = SDL_GetGPUDeviceDriver(gpu.device);
    Scene scene(gpu);
    scene.starBrightness = starBrightness;
    scene.glow = glow;
    scene.moonSize = moonSize; scene.showMoon = showMoon;
    scene.setSmoothing(std::max(0, smoothing));
    if (exposure > 0) { scene.exposure.fixed = true; scene.exposure.value = exposure; }

    if (eyes && (measure || !screenshot.empty()))   // needs no window or headset
    {
        begin();
        headset::test(gpu, scene, state, w, h, measure, screenshot);
        return 0;
    }
    if (!screenshot.empty())
    {
        const SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        scene.init(format);
        gpu.textures.push_back(gpu.createTexture(w, h, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET));
        SDL_GPUTexture* target = gpu.textures.back();
        scene.setLook(state.look());
        scene.settle(state.view(), w, h);
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        scene.draw(cmd, state.view(), w, h, target, 0);
        saveScreenshot(gpu, cmd, target, screenshot, w, h);
        SDL_Log("saved with %s, exposure %.3f, average brightness %.3f", name.c_str(), scene.exposure.value, scene.exposure.average);
        return 0;
    }

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
    if (fullscreen && !(setup && !touch)) flags |= SDL_WINDOW_FULLSCREEN;   // choosing a file is easier in a window
#ifdef SDL_PLATFORM_MACOS
    flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    SDL_Window* window = check(SDL_CreateWindow(AppName, 1280, 720, flags));
#if !defined(_WIN32) && !defined(SDL_PLATFORM_ANDROID) && !defined(SDL_PLATFORM_MACOS)   // the others take the icon from the program itself, in the size they need
    SDL_Surface* icon = loadSurface(root + "icon.png");
    if (!SDL_SetWindowIcon(window, icon)) SDL_Log("no window icon: %s", SDL_GetError());   // not every desktop has them
    SDL_DestroySurface(icon);
#endif
#ifdef SDL_PLATFORM_ANDROID
    // With two, the CPU and the GPU of a phone wait for each other.
    if (!SDL_SetGPUAllowedFramesInFlight(gpu.device, 3)) SDL_Log("no third picture: %s", SDL_GetError());
#endif
    claimWindow(gpu, window);
#ifdef SDL_PLATFORM_ANDROID
    SDL_SetWindowFullscreen(window, true);
#endif
    const SDL_GPUTextureFormat format = SDL_GetGPUSwapchainTextureFormat(gpu.device, window);
    const std::string touchSettings = root + "touch_settings.txt";
    Overlay overlay(gpu, format);
    Touch fingers;
    Background background(gpu, window, fingers);
    if (touch)
    {
        // What the user chose before. Those that were given when the app was started count more.
        std::ifstream in(touchSettings);
        std::string what;
        for (int value; in >> what >> value;)
        {
            if (what == "height" && value && std::find(options.begin(), options.end(), "--height") == options.end()) maxHeight = std::clamp(value, 720, 1080);
            if (what == "moon" && value) scene.showMoon = true;
            if (what == "random" && value) random = true;
        }
    }
    if (setup)
    {
        if (!touchSetup(gpu, window, overlay, fingers, background)) return 0;
        begin();
    }
    scene.init(format);

    if (measure)
    {
        gpu.textures.push_back(gpu.createTexture(w, h, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET));
        SDL_GPUTexture* target = gpu.textures.back();
        for (int shot = 0; shot < State::Shots; shot++)
        {
            const std::string shotName = State::shotName(shot);
            if (shotName != "0" && shotName != "1" && shotName != "1a" && shotName != "2b" && shotName != "7a") continue;
            state.play(State::Show, shot);
            state.time = 6;
            scene.setLook(state.look());
            scene.settle(state.view(), w, h);
            auto frames = [&](int count)
            {
                std::vector<SDL_GPUFence*> fences;
                const Uint64 start = SDL_GetTicksNS();
                for (int i = 0; i < count; i++)
                {
                    state.advance(1 / 60.0f);
                    SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
                    stopwatch.last = SDL_GetTicksNS();
                    scene.draw(cmd, state.view(), w, h, target, 1 / 60.0f);
                    scene.exposure.submit(cmd);
                    SDL_GPUCommandBuffer* end = check(SDL_AcquireGPUCommandBuffer(gpu.device));   // no more than two pictures at a time
                    fences.push_back(check(SDL_SubmitGPUCommandBufferAndAcquireFence(end)));
                    if (i > 1) check(SDL_WaitForGPUFences(gpu.device, true, &fences[i - 2], 1));
                }
                check(SDL_WaitForGPUIdle(gpu.device));
                for (SDL_GPUFence* f : fences) SDL_ReleaseGPUFence(gpu.device, f);
                return double(SDL_GetTicksNS() - start) / 1e6 / count;
            };
            frames(10);
            scene.atmosphereTime = 0;
            std::ostringstream text;
            text.precision(1);
            text << std::fixed << "shot " << shotName << ": " << frames(40) << " ms a picture, scattering tables " << scene.atmosphereTime / 40e6 << "; one step at a time:";
            stopwatch = {};
            stopwatch.on = true;
            frames(20);
            for (const auto& s : stopwatch.steps) text << " " << s.first << " " << s.second / 20e6 << ",";
            stopwatch = {};
            SDL_Log("%s", text.str().c_str());
        }
        return 0;
    }

    // Fullscreen covers the whole screen, without a title bar, taskbar or mouse pointer.
    auto setFullscreen = [&](bool on)
    {
        if (!SDL_SetWindowFullscreen(window, on)) { SDL_Log("no fullscreen: %s", SDL_GetError()); return; }
        fullscreen = on;
        if (on && !touch) SDL_HideCursor(); else SDL_ShowCursor();
    };
    if (fullscreen) setFullscreen(true);

    bool running = true, cut = true;   // cut: the picture jumps to something new
    Uint64 last = SDL_GetTicksNS(), counted = last;
    int frames = 0;
    std::string shown, stats;          // the scene and measurements in the debug title
    static Uint32 saveTo = SDL_RegisterEvents(1);   // sent when the dialog for the Android file closes

    enum { Show, Next, Path, Free, Sun, Pause, Settings, Back, QuitButton, Faster, Sharper, MoonButton, RandomButton };   // buttons
    bool settingsOpen = false;
    const Uint64 ButtonTime = 6000000000;                   // how long they stay
    Uint64 buttonsUntil = last + ButtonTime;
    bool moveSun = false;
    auto sceneName = [&] { return state.isFree() && moveSun ? std::string("Drag sun") : state.scene(); };
    int rate = 0;

    // The size to draw in, for a window of w by h pixels
    auto drawnSize = [&](int& w, int& h)
    {
        if (maxHeight <= 0 || h <= maxHeight) return;
        w = std::max(64, w * maxHeight / h);
        h = maxHeight;
    };
    struct Smaller   // what is drawn before it is enlarged
    {
        Gpu& gpu;
        SDL_GPUTexture* texture = nullptr;
        int w = 0, h = 0;
        ~Smaller() { SDL_ReleaseGPUTexture(gpu.device, texture); }
    } smaller{ gpu };
    DrawnMenu menu(overlay);
    auto frame = [&](Uint64 now)
    {
        float dt = std::min(0.1f, (now - last) * 1e-9f);
        last = now;
        if (state.advance(dt)) cut = true;
        scene.fade = state.fade();

        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) { SDL_Delay(50); return; }
        if (scene.setLook(state.look())) cut = true;
        int pw = 0, ph = 0;
        if (cut && SDL_GetWindowSizeInPixels(window, &pw, &ph) && pw > 0 && ph > 0)
        {
            drawnSize(pw, ph);
            scene.settle(state.view(), pw, ph);
            cut = false;
        }
        SDL_GPUCommandBuffer* cmd;
        SDL_GPUTexture* target;
        int w, h;
        nextPicture(gpu, window, cmd, target, w, h);
        if (target)
        {
            int sw = w, sh = h;
            drawnSize(sw, sh);
            if (sh == h) scene.draw(cmd, state.view(), w, h, target, dt);
            else
            {
                if (sw != smaller.w || sh != smaller.h)
                {
                    SDL_ReleaseGPUTexture(gpu.device, smaller.texture);
                    smaller.texture = nullptr;
                    smaller.texture = gpu.createTexture(sw, sh, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
                    smaller.w = sw; smaller.h = sh;
                }
                scene.draw(cmd, state.view(), sw, sh, smaller.texture, dt);
                SDL_GPUBlitInfo blit{};
                blit.source.texture = smaller.texture;
                blit.source.w = sw; blit.source.h = sh;
                blit.destination.texture = target;
                blit.destination.w = w; blit.destination.h = h;
                blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
                blit.filter = SDL_GPU_FILTER_LINEAR;
                SDL_BlitGPUTexture(cmd, &blit);
            }
            if (touch && now < buttonsUntil)
            {
                overlay.resize(w, h, 410);
                if (settingsOpen)
                {
                    overlay.setRows({ { "Picture", { { Faster, "Faster", {}, maxHeight == 720 }, { Sharper, "Sharper", {}, maxHeight != 720 } } },
                                      { "Show", { { MoonButton, "Moon", {}, scene.showMoon }, { RandomButton, "Random", {}, state.shuffle != 0 } } },
                                      { "", { { Back, "Back", {} }, { QuitButton, "Quit", {} } } } });
                }
                else
                {
                    std::vector<std::pair<int, std::string>> buttons = { { Show, "30 Shots" }, { Path, "Flight" } };
                    if (state.mode == State::Show || (state.still && state.shots)) buttons.push_back({ Next, "Next" });
                    buttons.push_back({ Free, "Drag" });
                    if (state.isFree()) buttons.push_back({ Sun, moveSun ? "Move view" : "Move sun" });
                    if (!state.still) buttons.push_back({ Pause, state.spin ? "Pause" : "Play" });
                    buttons.push_back({ Settings, "Settings" });
                    overlay.setButtons(buttons, state.isFree() ? Free : -1);
                }
                overlay.lines = { sceneName() + "   " + std::to_string(rate) + " fps   " + std::to_string(sw) + "x" + std::to_string(sh) };
                overlay.draw(cmd, target, fingers.pressed, false);
            }
            if (menu.open) menu.draw(cmd, target, w, h);
        }
        scene.exposure.submit(cmd);
        if (!target) { SDL_Delay(10); return; }
        frames++;
        const bool count = now - counted > 1000000000;
        if (count)
        {
            rate = int(frames * 1e9 / (now - counted) + 0.5);
            stats = ", " + name + ", " + std::to_string(rate) + " fps, scattering tables " + std::to_string(scene.atmosphereTime / frames / 1000) + " us per frame, exposure " + std::to_string(scene.exposure.value).substr(0, 5);
            counted = now;
            frames = 0;
            scene.atmosphereTime = 0;
        }
        if (info && (count || shown != sceneName()))   // once a second, and at once when the scene changes
        {
            shown = sceneName();
            std::string title = std::string(AppName) + " - " + shown;
            if (state.mode != State::Free) title += " at " + std::to_string(int(state.time)) + " of " + std::to_string(int(state.path.length())) + " s";
            SDL_SetWindowTitle(window, (title + stats).c_str());
        }
    };

    // What the keys and the menu do
    enum { Full = 1, Start, Flight, Following, Random, Look, MoveSun, Still, Moon, Save, Quit };
    auto command = [&](int c)
    {
        switch (c)
        {
        case Full: setFullscreen(!fullscreen); break;
        case Start: state.start(); state.spin = cut = true; break;
        case Flight: state.flight(); state.spin = cut = true; break;
        case Following: if (state.shots) { state.next(); state.spin = cut = true; } break;
        case Random: state.setRandom(!state.shuffle); break;
        case Look: if (state.still) { state.leaveFree(); cut = true; } else state.goFree(); moveSun = false; break;
        case MoveSun: moveSun = !moveSun && state.isFree(); break;
        case Still: if (!state.still) state.spin = !state.spin; break;
        case Moon: scene.showMoon = !scene.showMoon; break;
        case Save:
        {
            static const SDL_DialogFileFilter filters[] = { { "File for Android/Linux/Mac/VR", "dat" } };
            if (fullscreen) setFullscreen(false);
            SDL_ShowSaveFileDialog(fileChosen, &saveTo, window, filters, 1, PackName);
            break;
        }
        case Quit: running = false; break;
        }
        if (!state.isFree()) moveSun = false;
    };
    // x and y are a place in the window.
    auto openMenu = [&](float x, float y)
    {
        const bool free = state.isFree();
        const std::vector<MenuItem> items = {
            { Full, "Fullscreen", "F", fullscreen }, {},
            { Start, "Start sequence of 30 shots", "S" },
            { Flight, "Start continuous 3 minute flight", "C", state.mode == State::Path },
            { Following, "Next shot", "N", false, state.shots },
            { Random, "Random", "R", state.shuffle != 0 },
            { Look, "Drag to move the view", "D", free, state.still || !free },
            { MoveSun, "Drag to move the sun instead", "U", moveSun, free },
            { Still, "Pause", "P", !state.spin && !state.still, !state.still },
            { Moon, "Show moon", "M", scene.showMoon }, {},
            { Save, "Save .dat file for Android/Linux/Mac/VR...", "" },
            { Quit, "Quit", "" } };
#if defined(_WIN32) && !defined(EARTH_PANEL)
        if (!drawnMenu)
        {
            void* handle = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
            const float density = SDL_GetWindowPixelDensity(window);
            command(showWindowsMenu(handle, items, int(x * density), int(y * density), [&] { frame(SDL_GetTicksNS()); }));
            return;
        }
#endif
        int w = 1, h = 1;
        SDL_GetWindowSize(window, &w, &h);
        menu.show(items, x / std::max(1, w), y / std::max(1, h));
        SDL_ShowCursor();
    };
    float rightMoved = -1;   // how far the mouse went with its right button down, or -1
    while (running)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (menu.open)
            {
                bool used = false;
                const int chosen = menu.handle(e, window, used);
                if (!menu.open && fullscreen) SDL_HideCursor();
                command(chosen);
                if (used) continue;
            }
            if (e.type == SDL_EVENT_QUIT) running = false;            else if (e.type == saveTo)
            {
                if (const char* path = static_cast<const char*>(e.user.data1))
                {
                    std::string text = std::string("Saved ") + path + "\n\nCopy it to your phone or headset and choose it in the app. "
                                       "It has files from your PS3 firmware in it, so please do not share it.";
                    bool saved = true;
                    try { pack::save(root, path); }
                    catch (const std::exception& error) { text = error.what(); saved = false; }
                    SDL_ShowSimpleMessageBox(saved ? SDL_MESSAGEBOX_INFORMATION : SDL_MESSAGEBOX_ERROR, AppName, text.c_str(), window);
                }
                SDL_free(e.user.data1);
            }
            else if (touch && e.type != SDL_EVENT_KEY_DOWN) fingers.handle(e, window, overlay);
            else if (e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_LMASK))
            {
                if (!state.isFree()) continue;
                if (moveSun) state.dragSun(e.motion.xrel / 720, e.motion.yrel / 720);
                else state.drag(e.motion.xrel / 720, e.motion.yrel / 720);
            }
            else if (e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_RMASK))
            {
                if (rightMoved >= 0) rightMoved += std::fabs(e.motion.xrel) + std::fabs(e.motion.yrel);
                if (rightMoved > 4 && state.isFree()) state.dragSun(e.motion.xrel / 720, e.motion.yrel / 720);
            }
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_RIGHT) rightMoved = 0;
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_RIGHT)
            {
                const bool click = rightMoved >= 0 && (rightMoved <= 4 || !state.isFree());   // otherwise it moved the sun
                rightMoved = -1;
                if (click) openMenu(e.button.x, e.button.y);
            }
            else if (e.type == SDL_EVENT_MOUSE_WHEEL)
            {
                if (state.isFree()) state.zoom(std::pow(0.9f, e.wheel.y));
            }
            else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
            {
                if (e.key.key == SDLK_ESCAPE) { if (fullscreen) setFullscreen(false); else running = false; }
                else if (e.key.key == SDLK_F) command(Full);
                else if (e.key.key == SDLK_P) command(Still);
                else if (e.key.key == SDLK_D) command(Look);
                else if (e.key.key == SDLK_U) command(MoveSun);
                else if (e.key.key == SDLK_C) command(Flight);
                else if (e.key.key == SDLK_S) command(Start);
                else if (e.key.key == SDLK_N) command(Following);
                else if (e.key.key == SDLK_R) command(Random);
                else if (e.key.key == SDLK_M) command(Moon);
                else if (e.key.key == SDLK_APPLICATION && !touch)
                {
                    int w = 0, h = 0;
                    SDL_GetWindowSize(window, &w, &h);
                    openMenu(w / 2.0f, h / 2.0f);
                }
                else if (e.key.key == SDLK_L) state.shotLooks = !state.shotLooks;
                else if (e.key.key == SDLK_B) scene.glow = !scene.glow;
                else if (e.key.key == SDLK_E) scene.exposure.fixed = !scene.exposure.fixed;
                else if (e.key.key >= SDLK_0 && e.key.key <= SDLK_9) { state.showView(int(e.key.key - SDLK_0)); moveSun = false; }
            }
        }
        if (!background.ready()) { counted = SDL_GetTicksNS(); frames = 0; continue; }
        Uint64 now = SDL_GetTicksNS();
        if (touch)
        {
            const bool visible = now < buttonsUntil;
            if (fingers.pressed >= 0 && !visible) fingers.pressed = fingers.tapped = -1;
            if (fingers.tapped >= 0 && !visible) { fingers.tapped = -1; fingers.tappedPicture = true; }
            if (fingers.tapped >= 0) buttonsUntil = now + ButtonTime;
            else if (fingers.tappedPicture) buttonsUntil = visible ? 0 : now + ButtonTime;
            switch (fingers.tapped)
            {
            case Show: state.start(); state.spin = cut = true; break;
            case Next: state.next(); state.spin = cut = true; break;
            case Path: state.play(State::Path); state.spin = cut = true; break;
            case Free: if (state.still) { state.leaveFree(); cut = true; } else state.goFree(); moveSun = false; break;
            case Sun: moveSun = !moveSun; break;
            case Pause: state.spin = !state.spin; break;
            case Settings: settingsOpen = true; break;
            case Back: settingsOpen = false; break;
            case QuitButton: running = false; break;
            case Faster: maxHeight = 720; break;
            case Sharper: maxHeight = 1080; break;
            case MoonButton: scene.showMoon = !scene.showMoon; break;
            case RandomButton: state.setRandom(!state.shuffle); break;
            }
            if (fingers.tapped >= Faster)
            {
                std::ofstream out(touchSettings);
                out << "height " << maxHeight << "\nmoon " << int(scene.showMoon) << "\nrandom " << int(state.shuffle != 0) << "\n";
                if (!out.flush()) SDL_Log("the settings could not be saved");
            }
            if (now >= buttonsUntil) settingsOpen = false;
            if (state.isFree() && (fingers.dragX != 0 || fingers.dragY != 0))
            {
                if (moveSun && state.mode == State::Free)
                    state.dragSun(fingers.dragX, fingers.dragY);
                else state.drag(fingers.dragX, fingers.dragY);
            }
            if (state.isFree()) state.zoom(fingers.zoom);
            fingers.begin();
        }
        frame(now);
    }
    SDL_WaitForGPUIdle(gpu.device);
    background.release();
    SDL_DestroyWindow(window);
    return 0;
}

#ifndef EARTH_PANEL
int main(int argc, char** argv)
{
    try { return run(argc, argv); }
    catch (const std::exception& e)
    {
        SDL_Log("%s", e.what());
        // A box would hang a scripted run, so screenshots only log the error.
        bool scripted = false;
        for (int i = 1; i < argc; i++) scripted |= std::strcmp(argv[i], "--screenshot") == 0 || std::strcmp(argv[i], "--pack") == 0 || std::strcmp(argv[i], "--check") == 0 || std::strcmp(argv[i], "--metal") == 0;
        if (!scripted) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, AppName, e.what(), nullptr);
        return 1;
    }
}
#endif
