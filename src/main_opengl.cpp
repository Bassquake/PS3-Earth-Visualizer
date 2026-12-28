// Test program: draws the globe with the converted PS3 shaders CubeEarthLayer (surface, clouds, specular)
// and atm (atmosphere halo), used unmodified.
//
// The PS3 computed some shader inputs at runtime, so they are not in earth.qrc and are recreated here:
//   - in-scattering and extinction lookups (single Rayleigh scattering, using the constants in ATM.mnu)
//   - the specular power table (EARTH.mnu)
//   - the exposure tables, filled as pass-throughs so that tone mapping can happen in a final pass (HDR.mnu)
//
// World space: Earth has radius 1, +z is north, +x is longitude 0, +y is 90 degrees east.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#define GL_FUNCTIONS(X) \
    X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex) \
    X(PFNGLGETACTIVEUNIFORMBLOCKIVPROC, glGetActiveUniformBlockiv) \
    X(PFNGLGETUNIFORMINDICESPROC, glGetUniformIndices) X(PFNGLGETACTIVEUNIFORMSIVPROC, glGetActiveUniformsiv) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase) X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) X(PFNGLUNIFORM2FPROC, glUniform2f) \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture)
#define GL_CORE_FUNCTIONS(X) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, Clear, (GLbitfield)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) \
    X(void, BlendFunc, (GLenum, GLenum)) X(void, DepthMask, (GLboolean)) X(GLenum, GetError, (void)) \
    X(void, GenTextures, (GLsizei, GLuint*)) X(void, BindTexture, (GLenum, GLuint)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexParameterf, (GLenum, GLenum, GLfloat)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, DrawElements, (GLenum, GLsizei, GLenum, const void*)) X(void, DrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) X(void, PixelStorei, (GLenum, GLint))

namespace gl
{
#define X(type, name) type name;
GL_FUNCTIONS(X)
#undef X
#define X(ret, name, args) ret (APIENTRY* name) args;
GL_CORE_FUNCTIONS(X)
#undef X

template <typename T> void loadOne(T& f, const char* name)
{
    f = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    if (!f) throw std::runtime_error(std::string("missing OpenGL function ") + name);
}

void load()
{
#define X(type, name) loadOne(name, std::strncmp(#name, "gl", 2) == 0 ? #name : "gl" #name);
    GL_FUNCTIONS(X)
#undef X
#define X(ret, name, args) loadOne(name, "gl" #name);
    GL_CORE_FUNCTIONS(X)
#undef X
}
}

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

Mat4 perspective(float fovyDeg, float aspect, float zn, float zf)
{
    float t = 1 / std::tan(fovyDeg * Pi / 360);
    return { { { t / aspect, 0, 0, 0 }, { 0, t, 0, 0 }, { 0, 0, (zf + zn) / (zn - zf), 2 * zf * zn / (zn - zf) }, { 0, 0, -1, 0 } } };
}

// ---- atmosphere lookups ----

namespace atmosphere
{
constexpr float Top = 1.019f;                    // SHELL EPSILON
constexpr float H0 = 14.78f;                     // density = exp(-H0 * height fraction), about an 8 km scale height
const Vec3 SunColour = { 1.204f, 1.0f, 1.0f };   // SUN R/G/B
constexpr float SunIntensity = 16.0f;

Vec3 beta()
{
    // Rayleigh scattering for the wavelengths in ATM.mnu. The real vertical optical depth is about 0.1 at 0.55 um;
    // half of that is used because ATTN ATM. then doubles the result. Tuned by eye, not taken from Sony's data.
    auto b = [](float um) { return 0.055f * std::pow(0.55f / um, 4.0f) * H0 / (Top - 1); };
    return { b(0.75f), b(0.5639f), b(0.518f) };
}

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

// Optical depth from a height towards the sun, or a negative value when Earth is in the way.
struct SunDepth
{
    static constexpr int Heights = 48, Angles = 1024;
    std::vector<float> table = std::vector<float>(Heights * Angles);

    SunDepth()
    {
        for (int h = 0; h < Heights; h++)
            for (int a = 0; a < Angles; a++)
            {
                float r = 1 + (Top - 1) * h / (Heights - 1), mu = -0.3f + 1.3f * a / (Angles - 1);
                Vec3 o = { 0, 0, r }, d = { std::sqrt(std::max(0.0f, 1 - mu * mu)), 0, mu };
                table[h * Angles + a] = opticalDepth(o, o + d * std::max(0.0f, hit(o, d, Top, true)), 48);
            }
    }

    Vec3 transmittance(Vec3 p, Vec3 sun, Vec3 beta) const
    {
        float r = length(p), mu = dot(p, sun) / r;
        float horizon = -std::sqrt(std::max(0.0f, 1 - 1 / (r * r)));
        // The sun is half a degree wide, so it sets gradually.
        float visible = std::clamp((mu - horizon) / 0.0093f + 0.5f, 0.0f, 1.0f);
        if (visible <= 0) return { 0, 0, 0 };
        float y = std::clamp((r - 1) / (Top - 1), 0.0f, 1.0f) * (Heights - 1), x = std::clamp((mu + 0.3f) / 1.3f, 0.0f, 1.0f) * (Angles - 1);
        int y0 = std::min(int(y), Heights - 2), x0 = std::min(int(x), Angles - 2);
        float fy = y - y0, fx = x - x0;
        auto at = [&](int yy, int xx) { return table[yy * Angles + xx]; };
        float depth = (at(y0, x0) * (1 - fx) + at(y0, x0 + 1) * fx) * (1 - fy) + (at(y0 + 1, x0) * (1 - fx) + at(y0 + 1, x0 + 1) * fx) * fy;
        return exp(beta * -depth) * visible;
    }
};

// Light scattered towards the eye along the segment from a (near) to b (far).
Vec3 inScatter(const SunDepth& sunDepth, Vec3 a, Vec3 b, Vec3 sun)
{
    const int Steps = 16;
    Vec3 beta = atmosphere::beta(), sum = { 0, 0, 0 }, d = normalize(b - a);
    float step = length(b - a) / Steps, depth = 0, c = dot(d, sun);
    for (int i = 0; i < Steps; i++)
    {
        Vec3 p = a + (b - a) * ((i + 0.5f) / Steps);
        float rho = density(length(p)) * step;
        sum = sum + exp(beta * -(depth + rho / 2)) * sunDepth.transmittance(p, sun, beta) * rho;
        depth += rho;
    }
    return sum * beta * SunColour * (SunIntensity * 3 / (16 * Pi) * (1 + c * c));
}
}

// ---- OpenGL helpers ----

std::string root;

std::string readFile(const std::string& path)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) throw std::runtime_error("cannot read " + path);
    std::string s(static_cast<char*>(data), size);
    SDL_free(data);
    return s;
}

struct UniformBlock
{
    GLuint program = 0, buffer = 0, binding = 0;
    std::string name;
    std::vector<unsigned char> data;

    void init(GLuint prog, const char* block, GLuint bind)
    {
        program = prog; name = block; binding = bind;
        GLuint index = gl::glGetUniformBlockIndex(prog, block);
        if (index == GL_INVALID_INDEX) throw std::runtime_error("no uniform block " + name);
        GLint size = 0;
        gl::glGetActiveUniformBlockiv(prog, index, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
        data.resize(size);
        gl::glGenBuffers(1, &buffer);
    }

    void set(const char* member, const float* values, int count)
    {
        std::string full = name + "." + member;
        const char* p = full.c_str();
        GLuint index = GL_INVALID_INDEX;
        gl::glGetUniformIndices(program, 1, &p, &index);
        if (index == GL_INVALID_INDEX) throw std::runtime_error("no uniform " + full);
        GLint offset = 0;
        gl::glGetActiveUniformsiv(program, 1, &index, GL_UNIFORM_OFFSET, &offset);
        std::memcpy(data.data() + offset, values, count * sizeof(float));
    }
    void set(const char* member, std::initializer_list<float> v) { set(member, v.begin(), int(v.size())); }
    void set(const char* member, Vec3 v) { set(member, { v.x, v.y, v.z }); }
    void set(const char* member, const Mat4& m) { set((std::string(member) + "[0]").c_str(), m[0].data(), 16); }

    void bind()
    {
        gl::glBindBuffer(GL_UNIFORM_BUFFER, buffer);
        gl::glBufferData(GL_UNIFORM_BUFFER, data.size(), data.data(), GL_STREAM_DRAW);
        gl::glBindBufferBase(GL_UNIFORM_BUFFER, binding, buffer);
    }
};

GLuint compile(GLenum type, const std::string& source, const std::string& label)
{
    GLuint s = gl::glCreateShader(type);
    const char* p = source.c_str();
    gl::glShaderSource(s, 1, &p, nullptr);
    gl::glCompileShader(s);
    GLint ok = 0;
    gl::glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[4096] = "";
        gl::glGetShaderInfoLog(s, sizeof log, nullptr, log);
        throw std::runtime_error(label + ":\n" + log);
    }
    return s;
}

GLuint link(const std::string& vs, const std::string& fs, const std::string& label)
{
    GLuint p = gl::glCreateProgram();
    gl::glAttachShader(p, compile(GL_VERTEX_SHADER, vs, label + ".vert"));
    gl::glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs, label + ".frag"));
    gl::glLinkProgram(p);
    GLint ok = 0;
    gl::glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[4096] = "";
        gl::glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error(label + ":\n" + log);
    }
    return p;
}

GLuint loadProgram(const std::string& name)
{
    return link(readFile(root + "shaders/" + name + ".vert"), readFile(root + "shaders/" + name + ".frag"), name);
}

GLuint makeTexture(int w, int h, GLint internal, GLenum format, GLenum type, const void* pixels, GLint filter, GLint wrap)
{
    GLuint t = 0;
    gl::GenTextures(1, &t);
    gl::BindTexture(GL_TEXTURE_2D, t);
    gl::TexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, pixels);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    return t;
}

GLuint loadImage(const std::string& path, bool srgb)
{
    SDL_Surface* raw = SDL_LoadPNG(path.c_str());
    if (!raw) throw std::runtime_error("cannot load " + path + " (run prepare_textures.ps1 first): " + SDL_GetError());
    SDL_Surface* s = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(raw);
    if (!s) throw std::runtime_error(SDL_GetError());
    GLuint t = makeTexture(s->w, s->h, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels, GL_LINEAR, GL_CLAMP_TO_EDGE);
    SDL_DestroySurface(s);
    gl::glGenerateMipmap(GL_TEXTURE_2D);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl::TexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8.0f);
    return t;
}

void bindTexture(int unit, GLuint texture)
{
    gl::ActiveTexture(GL_TEXTURE0 + unit);
    gl::BindTexture(GL_TEXTURE_2D, texture);
}

struct Mesh
{
    GLuint vao = 0;
    int count = 0;

    // Each attribute is a vec4; attributes are interleaved.
    void init(const std::vector<float>& vertices, const std::vector<unsigned>& indices, const std::vector<GLuint>& locations)
    {
        GLuint buffers[2];
        gl::glGenVertexArrays(1, &vao);
        gl::glBindVertexArray(vao);
        gl::glGenBuffers(2, buffers);
        gl::glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
        gl::glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);
        gl::glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
        gl::glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned), indices.data(), GL_STATIC_DRAW);
        for (size_t i = 0; i < locations.size(); i++)
        {
            gl::glVertexAttribPointer(locations[i], 4, GL_FLOAT, GL_FALSE, GLsizei(locations.size() * 16), reinterpret_cast<void*>(i * 16));
            gl::glEnableVertexAttribArray(locations[i]);
        }
        count = int(indices.size());
    }

    void draw() const
    {
        gl::glBindVertexArray(vao);
        gl::DrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, nullptr);
    }
};

// ---- the scene ----

struct View { Vec3 eye, center, up, sun; };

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

class Scene
{
public:
    Uint64 atmosphereTime = 0;   // nanoseconds spent on the scattering tables

    void init()
    {
        earth = loadProgram("lib/gaia/CubeEarthLayer");
        earthVp.init(earth, "VertexParams", 17);
        earthFp.init(earth, "FragmentParams", 16);
        halo = loadProgram("lib/atm/atm");
        haloVp.init(halo, "VertexParams", 17);
        haloFp.init(halo, "FragmentParams", 16);

        for (int i = 0; i < 6; i++)
        {
            std::string n = std::to_string(i) + ".png";
            ground[i] = loadImage(root + "textures/ground_cm_" + n, false);
            specular[i] = loadImage(root + "textures/specular_" + n, false);
            clouds[i] = loadImage(root + "textures/clouds_" + n, false);
        }
        makeGrid();
        makeHalo();
        makeSpecularTable();
        makeExposureTables();
        std::vector<float> zero(4 * 4 * 4, 0.0f);
        noise = makeTexture(4, 4, GL_RGBA16F, GL_RGBA, GL_FLOAT, zero.data(), GL_NEAREST, GL_REPEAT);

        const char* vs = "#version 450\nout vec2 uv;\nvoid main(){ uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);"
                         " gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); }\n";
        const char* fs = "#version 450\nin vec2 uv; out vec4 col;\nlayout(binding = 0) uniform sampler2D hdr;\n"
                         "layout(location = 0) uniform vec2 params; // exposure, white level\n"
                         "void main(){\n  vec3 c = max(texture(hdr, uv).rgb, vec3(0.0)) * params.x;\n"
                         "  c = c * (1.0 + c / (params.y * params.y)) / (1.0 + c);\n"
                         "  col = vec4(clamp(c, 0.0, 1.0), 1.0); // GAMMA is 1 in INTERACT.mnu, so no display curve\n}\n";
        tone = link(vs, fs, "tone");
        gl::glGenVertexArrays(1, &emptyVao);
        gl::glGenFramebuffers(1, &hdrFbo);
    }

    void draw(const View& v, int w, int h, GLuint target)
    {
        resize(w, h);
        Uint64 start = SDL_GetTicksNS();
        updateAtmosphere(v);
        atmosphereTime += SDL_GetTicksNS() - start;

        gl::glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo);
        gl::Viewport(0, 0, w, h);
        gl::ClearColor(0, 0, 0, 1);
        gl::DepthMask(GL_TRUE);
        gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        gl::Enable(GL_DEPTH_TEST);
        gl::Enable(GL_CULL_FACE);

        float altitude = length(v.eye) - 1;
        Mat4 mvp = multiply(perspective(42.5f, float(w) / h, std::max(0.0005f, altitude * 0.2f), length(v.eye) + 2), lookAt(v.eye, v.center, v.up));
        drawEarth(v, mvp);
        drawHalo(v, mvp);

        gl::glBindFramebuffer(GL_FRAMEBUFFER, target);
        gl::Disable(GL_DEPTH_TEST);
        gl::glUseProgram(tone);
        gl::glUniform2f(0, 1.16f, 3.40918f);    // MAX EXPOSURE (SimpleAutoExp.mnu), WHITE LEVEL (HDR.mnu)
        bindTexture(0, hdrColour);
        gl::glBindVertexArray(emptyVao);
        gl::DrawArrays(GL_TRIANGLES, 0, 3);
        // Reading the error state waits for the driver, so only the first frame is checked.
        if (!checked)
        {
            checked = true;
            if (GLenum e = gl::GetError()) throw std::runtime_error("OpenGL error " + std::to_string(e));
        }
    }

private:
    GLuint earth = 0, halo = 0, tone = 0, emptyVao = 0, hdrFbo = 0, hdrColour = 0, hdrDepth = 0;
    GLuint specPow = 0, expose0 = 0, expose1 = 0, noise = 0, earthIv = 0, earthIe = 0, spaceIv = 0;
    GLuint ground[6], specular[6], clouds[6];
    UniformBlock earthVp, earthFp, haloVp, haloFp;
    Mesh grid, ring;
    atmosphere::SunDepth sunDepth;
    Vec3 axisX{}, axisY{}, axisZ{};
    float thetaMax = 0;
    int width = 0, height = 0;
    bool checked = false;

    void makeGrid()
    {
        const int N = 128;
        std::vector<float> v;
        std::vector<unsigned> idx;
        for (int y = 0; y <= N; y++)
            for (int x = 0; x <= N; x++)
            {
                float fx = float(x) / N, fy = float(y) / N;
                v.insert(v.end(), { fx, fy, fx, fy });   // zw is the coarser position for level-of-detail blending
            }
        for (unsigned y = 0; y < N; y++)
            for (unsigned x = 0; x < N; x++)
            {
                unsigned a = y * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1;
                idx.insert(idx.end(), { a, c, b, b, c, d });
            }
        grid.init(v, idx, { 0 });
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
        ring.init(v, idx, { 0, 8 });
    }

    void makeSpecularTable()
    {
        // x = cosine between reflection and sun, y = specular map (1 = sea)
        const int W = 512, H = 64;
        std::vector<float> t(W * H);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                float sea = float(y) / (H - 1), c = float(x) / (W - 1);
                float albedo = 0.036f + (0.058f - 0.036f) * sea, power = 20 + (10 - 20) * sea;
                t[y * W + x] = albedo * std::pow(c, power);
            }
        specPow = makeTexture(W, H, GL_R16F, GL_RED, GL_FLOAT, t.data(), GL_LINEAR, GL_CLAMP_TO_EDGE);
    }

    void makeExposureTables()
    {
        // The shaders look up colour * 8 in texels. These tables return the colour unchanged. The last row and
        // column stand for texel -1 so that, with repeat wrapping, values below half a texel stay exact.
        const int N = 1024;
        std::vector<float> a(N * N * 4), b(N * N * 4);
        auto value = [](int i) { return ((i == N - 1 ? -1 : i) + 0.5f) / 8; };
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++)
            {
                float* p = &a[(y * N + x) * 4];
                float* q = &b[(y * N + x) * 4];
                p[0] = value(x); p[1] = value(y);   // red, green
                q[2] = value(x); q[3] = 1;          // blue
            }
        expose0 = makeTexture(N, N, GL_RGBA32F, GL_RGBA, GL_FLOAT, a.data(), GL_LINEAR, GL_REPEAT);
        expose1 = makeTexture(N, N, GL_RGBA32F, GL_RGBA, GL_FLOAT, b.data(), GL_LINEAR, GL_REPEAT);
    }

    void resize(int w, int h)
    {
        if (w == width && h == height) return;
        width = w; height = h;
        // Old textures are simply redefined at the new size.
        if (!hdrColour)
        {
            hdrColour = makeTexture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT, nullptr, GL_NEAREST, GL_CLAMP_TO_EDGE);
            hdrDepth = makeTexture(w, h, GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr, GL_NEAREST, GL_CLAMP_TO_EDGE);
        }
        gl::ActiveTexture(GL_TEXTURE0);
        gl::BindTexture(GL_TEXTURE_2D, hdrColour);
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        gl::BindTexture(GL_TEXTURE_2D, hdrDepth);
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, w, h, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        gl::glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo);
        gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdrColour, 0);
        gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, hdrDepth, 0);
        if (gl::glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("incomplete framebuffer");
    }

    void upload(GLuint& texture, int w, int h, const std::vector<float>& data)
    {
        if (!texture) texture = makeTexture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT, data.data(), GL_LINEAR, GL_CLAMP_TO_EDGE);
        else
        {
            gl::BindTexture(GL_TEXTURE_2D, texture);
            gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, data.data());
        }
    }

    // The lookups use a frame whose z axis points at the eye, with the sun in the xz plane. x is then the
    // azimuth from the sun and y the angle from the point below the eye.
    void updateAtmosphere(const View& v)
    {
        using namespace atmosphere;
        gl::ActiveTexture(GL_TEXTURE0);
        axisZ = normalize(v.eye);
        Vec3 s = v.sun - axisZ * dot(v.sun, axisZ);
        if (length(s) < 1e-4f) s = std::fabs(axisZ.z) < 0.9f ? cross(axisZ, { 0, 0, 1 }) : cross(axisZ, { 1, 0, 0 });
        axisX = normalize(s);
        axisY = cross(axisZ, axisX);
        float d = length(v.eye);
        thetaMax = std::acos(1 / d);
        Vec3 beta = atmosphere::beta();
        auto position = [&](float theta, float phi)
        {
            return axisZ * std::cos(theta) + (axisX * std::cos(phi) + axisY * std::sin(phi)) * std::sin(theta);
        };
        auto entry = [&](Vec3 dir) { return v.eye + dir * std::max(0.0f, hit(v.eye, dir, Top, false)); };

        const int W = 64, H = 32;
        std::vector<float> iv(W * H * 4), space(W * H * 4), ie(256 * 4);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                float phi = Pi * (x + 0.5f) / W, t = (y + 0.5f) / H;

                Vec3 p = position(thetaMax * t, phi), dir = normalize(p - v.eye);
                Vec3 light = inScatter(sunDepth, entry(dir), p, v.sun);
                float sunlight = std::max(0.0f, dot(p, v.sun)) * sunDepth.transmittance(p * 1.00001f, v.sun, beta).y;
                float* o = &iv[(y * W + x) * 4];
                o[0] = light.x; o[1] = light.y; o[2] = light.z; o[3] = 1 - sunlight;

                // Halo: the ray that just touches a sphere of radius r
                float r = 1 + (Top - 1) * t;
                Vec3 q = position(std::acos(std::min(1.0f, r / d)), phi) * r;
                Vec3 dir2 = normalize(q - v.eye);
                Vec3 l = inScatter(sunDepth, entry(dir2), v.eye + dir2 * hit(v.eye, dir2, Top, true), v.sun);
                float* a = &space[(y * W + x) * 4];
                a[0] = l.x; a[1] = l.y; a[2] = l.z; a[3] = 1;
            }
        for (int x = 0; x < 256; x++)
        {
            float c = 1 / d + (1 - 1 / d) * (x + 0.5f) / 256;
            Vec3 p = position(std::acos(c), 0), dir = normalize(p - v.eye);
            Vec3 t = exp(beta * -opticalDepth(entry(dir), p, 48));
            float* o = &ie[x * 4];
            o[0] = t.x; o[1] = t.y; o[2] = t.z; o[3] = 1;
        }
        upload(earthIv, W, H, iv);
        upload(spaceIv, W, H, space);
        upload(earthIe, 256, 1, ie);
    }

    void drawEarth(const View& v, const Mat4& mvp)
    {
        gl::glUseProgram(earth);
        Mat4 toEye = { { { axisX.x, axisX.y, axisX.z, 0 }, { axisY.x, axisY.y, axisY.z, 0 }, { axisZ.x, axisZ.y, axisZ.z, 0 }, { 0, 0, 0, 1 } } };
        const float whole[4] = { 0, 0, 1, 2 };   // offset, scale, and the width of the texture on the unit cube
        earthVp.set("_OffsetAndScaleEarthCurrent", whole, 4);
        earthVp.set("_OffsetAndScaleEarthPrevious", whole, 4);
        earthVp.set("_OffsetAndScaleSpecular", whole, 4);
        earthVp.set("_OffsetAndScaleCloud", whole, 4);
        earthVp.set("_LOD", { 1000, 1001 });     // no level-of-detail blending
        earthVp.set("_MVP", mvp);
        earthVp.set("_MVPLast", mvp);
        earthVp.set("_FunkyRot", toEye);
        earthVp.set("_Setupx", { 1, 0, 0 });
        earthVp.set("_Setupz", { 0, 0, 1 });
        earthVp.set("_Eye", { v.eye.x, v.eye.y, v.eye.z, 1 });
        earthVp.set("_SunDirection", { v.sun.x, v.sun.y, v.sun.z, 0 });
        earthVp.set("_Params", { thetaMax, std::cos(thetaMax), 0, 0 });

        // Sunlight on the ground is column y - column x * lookup alpha. Blue falls off first, which reddens dusk.
        Vec3 sun = atmosphere::SunColour * atmosphere::SunIntensity;
        Mat4 stuff{};
        stuff[0][0] = sun.x * 1.0f; stuff[1][0] = sun.y * 1.04f; stuff[2][0] = sun.z * 1.1f;
        stuff[0][1] = sun.x; stuff[1][1] = sun.y; stuff[2][1] = sun.z;
        earthFp.set("_EarthStuff", stuff);
        earthFp.set("_Attn", { 0.038f, 2.176f });                       // ATTN EARTH, ATTN ATM.
        earthFp.set("_SunDirection", { v.sun.x, v.sun.y, v.sun.z, 0 });
        earthFp.set("_CloudParams", { 0.149992f, 0, 0.352999f, 0.305f });   // PARALLAX, BIAS, BLEND, BRIGHTNESS
        earthFp.set("_CloudShadowAndStretch", { 0.81f, 1, 0, 0 });      // SHADOW BIAS, SHADOW STREN

        bindTexture(4, earthIv);
        bindTexture(5, earthIe);
        bindTexture(6, specPow);
        bindTexture(13, noise);
        bindTexture(14, expose1);
        bindTexture(15, expose0);
        earthFp.bind();
        for (int i = 0; i < 6; i++)
        {
            // Columns of _Pos are the four corners, clockwise from the top left of the image.
            Face f = cubeFace(i);
            Vec3 c[4] = { f.center - f.right - f.down, f.center + f.right - f.down, f.center + f.right + f.down, f.center - f.right + f.down };
            Mat4 corners{};
            for (int k = 0; k < 4; k++) { corners[0][k] = c[k].x; corners[1][k] = c[k].y; corners[2][k] = c[k].z; corners[3][k] = 1; }
            earthVp.set("_Pos", corners);
            earthVp.bind();
            bindTexture(0, ground[i]);
            bindTexture(1, ground[i]);
            bindTexture(2, clouds[i]);
            bindTexture(3, specular[i]);
            grid.draw();
        }
    }

    void drawHalo(const View& v, const Mat4& mvp)
    {
        gl::glUseProgram(halo);
        haloVp.set("_ModelviewProjection", mvp);
        haloVp.set("_Eye", { v.eye.x, v.eye.y, v.eye.z, 1 });
        haloVp.set("_Setupx", axisX);
        haloVp.set("_Setupy", axisY);
        haloVp.set("_Setupz", axisZ);
        haloVp.bind();
        // Degrees the sun is above Earth's edge, which drives the sunrise glow.
        float sunAngle = std::acos(std::clamp(-dot(axisZ, v.sun), -1.0f, 1.0f)), earthAngle = std::asin(1 / length(v.eye));
        haloFp.set("_Params", { 0, 0, 1, 0.608f });                     // BLACK FADE
        haloFp.set("_AtmFactor", { 2.176f });                           // ATTN ATM.
        haloFp.set("_AsahiIndicator", { std::clamp((sunAngle - earthAngle) * 180 / Pi, -4.0f, 3.5f) });
        haloFp.set("_Asahi", { 10.4f, 0.2f, -4, 3.5f });                // ASAHI U, V, START, END
        haloFp.bind();
        bindTexture(0, spaceIv);
        bindTexture(14, expose1);
        bindTexture(15, expose0);
        gl::Enable(GL_BLEND);
        gl::BlendFunc(GL_ONE, GL_ONE);
        gl::DepthMask(GL_FALSE);
        gl::Disable(GL_CULL_FACE);
        ring.draw();
        gl::Disable(GL_BLEND);
        gl::DepthMask(GL_TRUE);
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

struct State
{
    float lon = 20, lat = 15, distance = 3.6f, sunLon = 60, sunLat = 8;
    int sony = -1;
    bool spin = true;

    View view() const
    {
        View v;
        if (sony >= 0) v = SonyViews[sony];
        else v = { fromLonLat(lon, lat) * distance, { 0, 0, 0 }, { 0, 0, 1 }, {} };
        v.sun = sony >= 0 ? normalize({ 0.988368f, 0, 0.152079f }) : fromLonLat(sunLon, sunLat);
        return v;
    }
};

void saveScreenshot(const std::string& path, int w, int h)
{
    std::vector<unsigned char> pixels(w * h * 4), flipped(w * h * 4);
    gl::PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl::ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (int y = 0; y < h; y++) std::memcpy(&flipped[y * w * 4], &pixels[(h - 1 - y) * w * 4], w * 4);
    SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, flipped.data(), w * 4);
    if (!s || !SDL_SavePNG(s, path.c_str())) throw std::runtime_error(std::string("cannot save screenshot: ") + SDL_GetError());
    SDL_DestroySurface(s);
}

int run(int argc, char** argv)
{
    State state;
    std::string screenshot;
    root = std::string(SDL_GetBasePath()) + "../";
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        auto next = [&]() -> const char* { if (++i >= argc) throw std::runtime_error("missing value after " + a); return argv[i]; };
        if (a == "--lon") state.lon = std::stof(next());
        else if (a == "--lat") state.lat = std::stof(next());
        else if (a == "--distance") state.distance = std::stof(next());
        else if (a == "--sun-lon") state.sunLon = std::stof(next());
        else if (a == "--sun-lat") state.sunLat = std::stof(next());
        else if (a == "--view") state.sony = std::clamp(std::stoi(next()), 0, 9);
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--root") root = std::string(next()) + "/";
        else throw std::runtime_error("unknown option " + a);
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | (screenshot.empty() ? 0 : SDL_WINDOW_HIDDEN);
    SDL_Window* window = SDL_CreateWindow("PS3 Earth shader test", 1280, 720, flags);
    if (!window) throw std::runtime_error(SDL_GetError());
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) throw std::runtime_error(SDL_GetError());
    gl::load();
    SDL_GL_SetSwapInterval(1);

    Scene scene;
    scene.init();

    if (!screenshot.empty())
    {
        // A hidden window's own framebuffer is not reliable to read, so draw to a texture.
        const int w = 1280, h = 720;
        GLuint texture = makeTexture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr, GL_NEAREST, GL_CLAMP_TO_EDGE), fbo = 0;
        gl::glGenFramebuffers(1, &fbo);
        gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        scene.draw(state.view(), w, h, fbo);
        saveScreenshot(screenshot, w, h);
        return 0;
    }

    bool running = true;
    Uint64 last = SDL_GetTicksNS(), counted = last;
    int frames = 0;
    while (running)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_EVENT_QUIT) running = false;
            else if (e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_LMASK))
            {
                state.sony = -1;
                float speed = 0.12f * std::min(1.5f, state.distance - 1);
                state.lon -= e.motion.xrel * speed;
                state.lat = std::clamp(state.lat + e.motion.yrel * speed, -89.0f, 89.0f);
            }
            else if (e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_RMASK))
            {
                state.sunLon += e.motion.xrel * 0.3f;
                state.sunLat = std::clamp(state.sunLat - e.motion.yrel * 0.1f, -23.4f, 23.4f);
            }
            else if (e.type == SDL_EVENT_MOUSE_WHEEL)
                state.distance = 1 + std::clamp((state.distance - 1) * std::pow(0.9f, e.wheel.y), 0.05f, 9.0f);
            else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
            {
                if (e.key.key == SDLK_ESCAPE) running = false;
                else if (e.key.key == SDLK_SPACE) state.spin = !state.spin;
                else if (e.key.key == SDLK_O) state.sony = -1;
                else if (e.key.key >= SDLK_0 && e.key.key <= SDLK_9) state.sony = int(e.key.key - SDLK_0);
            }
        }
        Uint64 now = SDL_GetTicksNS();
        float dt = std::min(0.1f, (now - last) * 1e-9f);
        last = now;
        if (state.spin) { state.lon += dt * 1.5f; state.sunLon -= dt * 3; }

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w <= 0 || h <= 0 || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) { SDL_Delay(50); continue; }
        scene.draw(state.view(), w, h, 0);
        SDL_GL_SwapWindow(window);
        frames++;
        if (now - counted > 1000000000)
        {
            std::string title = "PS3 Earth shader test - " + std::to_string(int(frames * 1e9 / (now - counted) + 0.5)) + " fps, " + "scattering tables " + std::to_string(scene.atmosphereTime / frames / 1000) + " us per frame";
            SDL_SetWindowTitle(window, title.c_str());
            counted = now;
            frames = 0;
            scene.atmosphereTime = 0;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    try { return run(argc, argv); }
    catch (const std::exception& e)
    {
        SDL_Log("%s", e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "PS3 Earth shader test", e.what(), nullptr);
        return 1;
    }
}
