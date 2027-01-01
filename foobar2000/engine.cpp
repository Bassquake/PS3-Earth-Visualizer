// See engine.h. The Earth itself is the code of the program.

#define EARTH_PANEL
#include "../src/main.cpp"

#include "engine.h"

#define SDL_MAIN_HANDLED   // foobar2000 has the main
#include <SDL3/SDL_main.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace engine
{
namespace
{
constexpr wchar_t ClassName[] = L"PS3EarthPicture";

std::mutex mutex;                    // for everything up to thread
std::condition_variable wake;
std::string own, data;
std::vector<HWND> panels;            // the newest last
std::vector<Action> actions;
float dragX = 0, dragY = 0, wheel = 0;   // since the last picture
std::string qrc;                     // to prepare the files from
std::string font;                    // to copy
Track track;
Uint64 trackTime = 0;                // when it was like that
Hide hidden = Hide::Nothing;
bool moonShown = false;
bool randomOrder = false;
bool quitting = false, again = false;
Info current;

std::thread thread;
HANDLE let_go = nullptr;             // set when current.shownIn becomes empty

HINSTANCE instance()
{
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&instance), &m);
    return m;
}

void setStatus(Status status, const std::string& text = "")
{
    std::lock_guard lock(mutex);
    if (current.status == status && current.text == text) return;
    current.status = status;
    current.text = text;
    for (HWND panel : panels) PostMessageW(panel, Changed, 0, 0);
}

bool canBeSeen(HWND panel)
{
    RECT r;
    return IsWindowVisible(panel) && !IsIconic(GetAncestor(panel, GA_ROOT)) && GetClientRect(panel, &r) && r.right > 0 && r.bottom > 0;
}

// The window to draw on: a child of the panel, made by this thread because SDL wants that. It is disabled, so that the
// mouse goes to the panel.
struct Picture
{
    Gpu& gpu;
    HWND panel, window = nullptr;
    SDL_Window* sdl = nullptr;
    bool claimed = false;

    Picture(Gpu& g, HWND p) : gpu(g), panel(p)
    {
        RECT r{};
        GetClientRect(panel, &r);
        window = CreateWindowExW(WS_EX_NOPARENTNOTIFY, ClassName, L"", WS_CHILD | WS_VISIBLE | WS_DISABLED, 0, 0, r.right, r.bottom, panel, nullptr, instance(), nullptr);
        if (!window) return;   // the panel is going away
        SDL_PropertiesID options = SDL_CreateProperties();
        SDL_SetPointerProperty(options, SDL_PROP_WINDOW_CREATE_WIN32_HWND_POINTER, window);
        sdl = SDL_CreateWindowWithProperties(options);
        SDL_DestroyProperties(options);
        claimed = sdl && SDL_ClaimWindowForGPUDevice(gpu.device, sdl);
        if (!claimed)
        {
            const std::string error = SDL_GetError();
            close();
            throw std::runtime_error(error);
        }
    }
    ~Picture() { close(); }
    Picture(const Picture&) = delete;
    Picture& operator=(const Picture&) = delete;

    void close()
    {
        if (claimed) { SDL_WaitForGPUIdle(gpu.device); SDL_ReleaseWindowFromGPUDevice(gpu.device, sdl); }
        if (sdl) SDL_DestroyWindow(sdl);   // leaves the window itself alone
        if (window) DestroyWindow(window);
        claimed = false;
        sdl = nullptr;
        window = nullptr;
    }

    void fit()
    {
        RECT to, now;
        if (GetClientRect(panel, &to) && GetClientRect(window, &now) && (to.right != now.right || to.bottom != now.bottom))
            SetWindowPos(window, nullptr, 0, 0, to.right, to.bottom, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE);
    }
};

// Puts the track over the picture.
struct TrackOverlay
{
    Gpu& gpu;
    Pipeline pipeline;
    SDL_GPUSampler* sampler;
    TrackPicture picture;
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTransferBuffer* transfer = nullptr;
    int w = 0, h = 0;   // of the texture

    TrackOverlay(Gpu& g, SDL_GPUTextureFormat format) : gpu(g), picture(root + "font.ttf")
    {
        PipelineOptions o{ format };
        o.vertexShader = "shaders/tone";
        o.over = true;
        pipeline.init(gpu, "shaders/ui", o);
        sampler = gpu.createSampler(SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
    }
    ~TrackOverlay() { release(); }
    TrackOverlay(const TrackOverlay&) = delete;
    TrackOverlay& operator=(const TrackOverlay&) = delete;

    void release()
    {
        SDL_ReleaseGPUTexture(gpu.device, texture);
        SDL_ReleaseGPUTransferBuffer(gpu.device, transfer);
        texture = nullptr; transfer = nullptr;
        w = h = 0;
    }

    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, int width, int height)
    {
        Track now;
        Hide step;
        {
            std::lock_guard lock(mutex);
            now = track;
            step = hidden;
            if (!now.paused) now.position += (SDL_GetTicksNS() - trackTime) * 1e-9;
        }
        const bool changed = picture.draw(now, step, width, height);
        if (!picture.height) return;
        if (changed)
        {
            if (w != picture.width || h != picture.height)
            {
                release();
                w = picture.width; h = picture.height;
                texture = gpu.createTexture(w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
                transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, w * h * 4);
            }
            gpu.fill(transfer, picture.pixels.data(), Uint32(picture.pixels.size()));
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            gpu.copyToTexture(copy, transfer, texture, w, h);
            SDL_EndGPUCopyPass(copy);
        }
        SDL_GPUColorTargetInfo colour{};
        colour.texture = target;
        colour.load_op = SDL_GPU_LOADOP_LOAD;
        colour.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colour, 1, nullptr);
        const SDL_GPUViewport strip{ 0, float(height - h), float(w), float(h), 0, 1 };
        SDL_SetGPUViewport(pass, &strip);
        pipeline.set("picture", texture, sampler);
        pipeline.apply(cmd, pass);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
};

// Where the PS3's font is in an unpacked firmware that has this earth.qrc in its place.
std::string findFont(const std::string& earth)
{
    const std::string folder = earth.substr(0, earth.find_last_of("/\\") + 1) + "../../../data/font/";
    for (const char* name : { "SCE-PS3-RD-R-LATIN2.TTF", "SCE-PS3-RD-R-LATIN.TTF" }) if (exists(folder + name)) return folder + name;
    return "";
}

// What the panels have in common while at least one is open.
struct Earth
{
    Gpu gpu;
    std::unique_ptr<Scene> scene;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::unique_ptr<Picture> picture;
    std::unique_ptr<TrackOverlay> overlay;
    bool cut = true;
    Uint64 last = 0;

    Earth()
    {
        gpu.init("", false);
        // Pictures are made for the format of a window. A hidden one tells it, so that loading is done before the panel changes.
        SDL_Window* probe = check(SDL_CreateWindow("", 64, 64, SDL_WINDOW_HIDDEN));
        if (SDL_ClaimWindowForGPUDevice(gpu.device, probe))
        {
            format = SDL_GetGPUSwapchainTextureFormat(gpu.device, probe);
            SDL_ReleaseWindowFromGPUDevice(gpu.device, probe);
        }
        SDL_DestroyWindow(probe);
        check(format != SDL_GPU_TEXTUREFORMAT_INVALID);
        scene = std::make_unique<Scene>(gpu);
        scene->init(format);
        overlay = std::make_unique<TrackOverlay>(gpu, format);
    }
    ~Earth() { hide(); }

    void hide()
    {
        picture.reset();
        std::lock_guard lock(mutex);
        if (!current.shownIn) return;
        current.shownIn = nullptr;
        SetEvent(let_go);
        for (HWND panel : panels) PostMessageW(panel, Changed, 0, 0);
    }

    // Returns false if the panel is gone.
    bool show(HWND panel)
    {
        if (picture && picture->panel == panel) return true;
        hide();
        {
            std::lock_guard lock(mutex);   // from here on remove() waits for hide()
            if (std::find(panels.begin(), panels.end(), panel) == panels.end()) return false;
            current.shownIn = panel;
            ResetEvent(let_go);
            for (HWND p : panels) PostMessageW(p, Changed, 0, 0);
        }
        picture = std::make_unique<Picture>(gpu, panel);
        if (!picture->window) { hide(); return false; }
        cut = true;
        last = SDL_GetTicksNS();
        return true;
    }

    // free: the user's own camera, or none; the shot stands still behind it
    void draw(State& state, const FreeCamera* free)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {}
        picture->fit();
        { std::lock_guard lock(mutex); scene->showMoon = moonShown; }
        const Uint64 now = SDL_GetTicksNS();
        const float dt = std::min(0.1f, (now - last) * 1e-9f);
        last = now;
        if (!free && state.advance(dt)) cut = true;
        scene->fade = free ? 1 : state.fade();
        const View view = free ? free->view : state.view();
        if (scene->setLook(state.look())) cut = true;
        int w = 0, h = 0;
        if (cut && SDL_GetWindowSizeInPixels(picture->sdl, &w, &h) && w > 0 && h > 0)
        {
            scene->settle(view, w, h);
            cut = false;
        }
        SDL_GPUCommandBuffer* cmd;
        SDL_GPUTexture* target;
        nextPicture(gpu, picture->sdl, cmd, target, w, h);
        if (target)
        {
            scene->draw(cmd, view, w, h, target, dt);
            overlay->draw(cmd, target, w, h);
        }
        scene->exposure.submit(cmd);
        if (!target) SDL_Delay(10);
    }
};

// Waits a moment, or until something is asked for. Windows' messages for the picture still get answered.
void rest(std::unique_lock<std::mutex>& lock, bool window)
{
    wake.wait_for(lock, std::chrono::milliseconds(window ? 30 : 250));
    if (!window) return;
    lock.unlock();
    SDL_PumpEvents();
    lock.lock();
}

void work()
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    std::unique_ptr<Earth> earth;
    State state;
    int leftShot = 0;       // where the show was when the main camera path began
    float leftTime = 0;
    FreeCamera camera;
    bool free = false, moveSun = false;
    bool playing = false, failed = false, started = false;
    for (;;)
    {
        HWND panel = nullptr;
        std::string from, newFont;
        std::vector<Action> todo;
        float dx = 0, dy = 0, steps = 0;
        bool random = false;
        {
            std::unique_lock lock(mutex);
            if (quitting) break;
            if (again) { failed = again = false; }
            for (size_t i = panels.size(); i-- > 0 && !panel;) if (canBeSeen(panels[i])) panel = panels[i];
            const bool shown = current.shownIn != nullptr;
            const bool leave = shown && std::find(panels.begin(), panels.end(), current.shownIn) == panels.end();
            const bool close = panels.empty() && earth;   // give the memory back
            if ((!panel || failed) && !leave && !close) { rest(lock, shown); if (earth) earth->last = SDL_GetTicksNS(); continue; }
            if (leave || close)
            {
                lock.unlock();
                if (close) earth.reset(); else earth->hide();
                continue;
            }
            from.swap(qrc);
            newFont.swap(font);
            todo.swap(actions);
            random = randomOrder;
            std::swap(dx, dragX); std::swap(dy, dragY); std::swap(steps, wheel);
        }
        try
        {
            if (!started) { check(SDL_Init(SDL_INIT_VIDEO)); started = true; }
            if (!exists(root + pack::LastFile))
            {
                if (from.empty())
                {
                    setStatus(Status::NeedsFiles);
                    std::unique_lock lock(mutex);
                    if (qrc.empty() && !quitting) rest(lock, false);
                    continue;
                }
                std::string problem;
                const std::string file = findQrc(from, problem);
                if (file.empty()) throw std::runtime_error(problem);
                SDL_CreateDirectory(root.substr(0, root.size() - 1).c_str());
                const auto progress = [](const std::string& step) { setStatus(Status::Preparing, step); std::lock_guard lock(mutex); return !quitting; };
                if (!runSetup(own, file, nullptr, progress)) continue;
                if (newFont.empty()) newFont = findFont(file);
            }
            if (!newFont.empty())
            {
                if (earth) earth->overlay.reset();   // it has the old one open
                if (!SDL_CopyFile(newFont.c_str(), (root + "font.ttf").c_str())) SDL_Log("no font: %s", SDL_GetError());
                if (earth) earth->overlay = std::make_unique<TrackOverlay>(earth->gpu, earth->format);
            }
            { std::lock_guard lock(mutex); current.prepared = true; current.font = exists(root + "font.ttf"); }
            if (!earth) { setStatus(Status::Starting); earth = std::make_unique<Earth>(); }
            state.setRandom(random);
            if (!playing) { state.start(); playing = true; }
            for (Action a : todo)
            {
                if (a == Action::NewTrack && (state.mode != State::Show || !state.spin || free)) continue;
                if (a == Action::Pause && free) continue;   // it stands still anyway
                if (a == Action::Pause) state.spin = !state.spin;
                else if (a == Action::Sun) moveSun = !moveSun && free;
                else if (a == Action::Free)
                {
                    free = !free;
                    if (free) camera.start(state.view()); else earth->cut = true;
                    moveSun = false;
                }
                else if (a == Action::Path && state.mode == State::Path && !free)
                {
                    state.play(State::Show, leftShot);
                    state.time = leftTime;
                    state.spin = earth->cut = true;
                }
                else
                {
                    const bool show = state.mode == State::Show;
                    if (a == Action::Path && show) { leftShot = state.shot; leftTime = state.time; }
                    if (a == Action::Path) state.play(State::Path);
                    else if (show && a != Action::Restart) state.next();
                    else state.start();
                    free = moveSun = false;
                    state.spin = earth->cut = true;
                }
            }
            if (free)
            {
                if (moveSun) camera.dragSun(dx, dy, state.moon); else camera.drag(dx, dy);
                if (steps != 0) camera.zoom(std::pow(0.9f, steps));
            }
            if (!earth->show(panel)) continue;
            setStatus(Status::Running);
            {
                std::lock_guard lock(mutex);
                current.path = state.mode == State::Path && !free;
                current.free = free;
                current.sun = moveSun;
                current.paused = !state.spin;
            }
            earth->draw(state, free ? &camera : nullptr);
        }
        catch (const std::exception& e)
        {
            const std::string text = e.what();
            earth.reset();
            failed = true;
            setStatus(Status::Failed, text);
        }
    }
    earth.reset();
    if (started) SDL_Quit();
    if (SUCCEEDED(com)) CoUninitialize();
}
}

void configure(const std::string& ownFolder, const std::string& dataFolder)
{
    own = ownFolder;
    data = dataFolder;
}

void add(HWND panel)
{
    std::lock_guard lock(mutex);
    panels.push_back(panel);
    if (!thread.joinable() && !quitting)
    {
        WNDCLASSW c{};
        c.lpfnWndProc = DefWindowProcW;
        c.hInstance = instance();
        c.lpszClassName = ClassName;
        RegisterClassW(&c);
        let_go = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        root = data;
        ownRoot = own;
        thread = std::thread(work);
    }
    wake.notify_all();
}

// Waits for the drawing thread, answering what its windows ask of this thread meanwhile. Otherwise both could wait forever.
static void waitFor(HANDLE handle)
{
    for (;;)
    {
        const DWORD result = MsgWaitForMultipleObjects(1, &handle, FALSE, INFINITE, QS_SENDMESSAGE);
        if (result != WAIT_OBJECT_0 + 1) return;
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

void remove(HWND panel)
{
    {
        std::lock_guard lock(mutex);
        panels.erase(std::remove(panels.begin(), panels.end(), panel), panels.end());
        wake.notify_all();
        if (current.shownIn != panel) return;
    }
    waitFor(let_go);
}

void prefer(HWND panel)
{
    std::lock_guard lock(mutex);
    const auto it = std::find(panels.begin(), panels.end(), panel);
    if (it != panels.end()) std::rotate(it, it + 1, panels.end());
    wake.notify_all();
}

void act(Action action)
{
    std::lock_guard lock(mutex);
    if (action == Action::NewTrack && !current.shownIn) return;   // nobody sees it, and they would pile up
    actions.push_back(action);
    wake.notify_all();
}

void drag(float x, float y)
{
    std::lock_guard lock(mutex);
    dragX += x;
    dragY += y;
}

void zoom(float steps)
{
    std::lock_guard lock(mutex);
    wheel += steps;
}

void prepare(const std::string& file)
{
    std::lock_guard lock(mutex);
    qrc = file;
    again = true;
    wake.notify_all();
}

void setTrack(const Track& t)
{
    std::lock_guard lock(mutex);
    track = t;
    trackTime = SDL_GetTicksNS();
}

void setHidden(Hide hide)
{
    std::lock_guard lock(mutex);
    hidden = hide;
}

void showMoon(bool show)
{
    std::lock_guard lock(mutex);
    moonShown = show;
}

void setRandom(bool random)
{
    std::lock_guard lock(mutex);
    randomOrder = random;
}

void setFont(const std::string& file)
{
    std::lock_guard lock(mutex);
    font = file;
    wake.notify_all();
}

void retry()
{
    std::lock_guard lock(mutex);
    again = true;
    wake.notify_all();
}

void quit()
{
    {
        std::lock_guard lock(mutex);
        quitting = true;
        wake.notify_all();
    }
    if (!thread.joinable()) return;
    waitFor(thread.native_handle());
    thread.join();
}

Info info()
{
    std::lock_guard lock(mutex);
    return current;
}
}
