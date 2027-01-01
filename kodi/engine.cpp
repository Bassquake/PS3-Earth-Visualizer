// See engine.h. The Earth itself is the code of the program.

#define EARTH_PANEL
#include "../src/main.cpp"

#include "engine.h"
#include "prepare.h"

#define SDL_MAIN_HANDLED   // Kodi has the main
#include <SDL3/SDL_main.h>

#include <condition_variable>
#include <mutex>
#include <thread>

struct Engine::Private
{
    mutable std::mutex mutex;            // for everything up to thread
    std::condition_variable wake;
    bool quitting = false, wanted = true, ready = false;
    Settings settings;
    int width = 0, height = 0;           // of Kodi's picture
    int steps = 0;
    bool leaving = false;                // to the next shot, for the next track
    float remaining = 1e9f;              // of the track, in seconds
    bool changeShow = false;
    Engine::Show what = Engine::Show::Shots;
    Picture newest;
    std::string trouble;

    std::thread thread;

    Place place;   // only the thread uses it while that runs

    std::string setup;             // the folder of setup.ps1
    std::unique_ptr<Preparation> preparation;

    // What is drawn on, and read back to memory. Release it before gpu.
    struct Canvas
    {
        static constexpr SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        Gpu& gpu;
        int w = 0, h = 0;
        SDL_GPUTexture* target = nullptr;
        SDL_GPUTransferBuffer* transfer = nullptr;

        explicit Canvas(Gpu& g) : gpu(g) {}
        ~Canvas() { release(); }
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;

        void release()
        {
            SDL_WaitForGPUIdle(gpu.device);
            SDL_ReleaseGPUTexture(gpu.device, target);
            SDL_ReleaseGPUTransferBuffer(gpu.device, transfer);
            target = nullptr; transfer = nullptr;
        }

        // For a picture of this size of Kodi's, drawn with at most that many lines. True if it is another size than before.
        bool fit(int wide, int high, int most)
        {
            const float scale = std::min(1.0f, float(most) / std::max(1, high));
            wide = std::max(16, int(wide * scale + 0.5f));
            high = std::max(16, int(high * scale + 0.5f));
            if (wide == w && high == h) return false;
            release();
            w = wide; h = high;
            target = gpu.createTexture(w, h, Format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
            transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, w * h * 4);
            return true;
        }

        // Submits cmd and waits for it.
        void read(SDL_GPUCommandBuffer* cmd, Picture& picture)
        {
            SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureRegion from{};
            from.texture = target;
            from.w = w; from.h = h; from.d = 1;
            SDL_GPUTextureTransferInfo to{};
            to.transfer_buffer = transfer;
            SDL_DownloadFromGPUTexture(pass, &from, &to);
            SDL_EndGPUCopyPass(pass);
            SDL_GPUFence* fence = check(SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
            const bool done = SDL_WaitForGPUFences(gpu.device, true, &fence, 1);
            SDL_ReleaseGPUFence(gpu.device, fence);
            check(done);

            picture.w = w; picture.h = h;
            picture.pixels.resize(size_t(w) * h * 4);
            std::memcpy(picture.pixels.data(), check(SDL_MapGPUTransferBuffer(gpu.device, transfer, false)), picture.pixels.size());
            SDL_UnmapGPUTransferBuffer(gpu.device, transfer);
        }
    };

    void publish(Picture& picture)
    {
        std::lock_guard lock(mutex);
        wanted = false;
        std::swap(newest, picture);
        ready = true;
    }

    // Adds text to lines, with a new line where it gets too long.
    static void wrap(std::vector<std::string>& lines, const std::string& text, const std::string& mark, size_t most)
    {
        std::istringstream words(text);
        std::string word, line;
        while (words >> word)
        {
            if (!line.empty() && line.size() + 1 + word.size() > most) { lines.push_back(mark + line); line.clear(); }
            line += (line.empty() ? "" : " ") + word;
        }
        if (!line.empty()) lines.push_back(mark + line);
    }

    // Makes the files from earth.qrc, and shows how far that is, or what the user has to do. False if the add-on stops.
    bool getFiles(Gpu& gpu, Canvas& canvas)
    {
        Overlay overlay(gpu, Canvas::Format);
        Picture picture;
        std::string tried, problem;
        bool busy = preparation->running();   // it was started before Kodi loaded the add-on again
        for (std::vector<std::string> shown;;)
        {
            Settings now;
            int wide = 0, high = 0;
            {
                std::unique_lock lock(mutex);
                if (wake.wait_for(lock, std::chrono::milliseconds(100), [&] { return quitting; })) return false;
                now = settings;
                wide = width; high = height;
            }
            SDL_Event e;
            while (SDL_PollEvent(&e)) {}

            if (busy && !preparation->running())
            {
                busy = false;
                if (!exists(root + pack::LastFile)) problem = "The files could not be prepared. " + preparation->error();
            }
            if (!busy && exists(root + pack::LastFile)) return true;
            if (!busy && now.qrc != tried)
            {
                tried = now.qrc;
                problem.clear();
                const std::string file = tried.empty() ? "" : findQrc(tried, problem);
                if (!file.empty())
                {
                    SDL_CreateDirectory(root.substr(0, root.size() - 1).c_str());
                    preparation->start(setup + "setup.ps1", file, root.substr(0, root.size() - 1));
                    busy = true;
                }
            }

            const bool resized = canvas.fit(wide, high, now.maxHeight);
            overlay.resize(canvas.w, canvas.h);
            const size_t most = overlay.width / 8 - 4;
            std::vector<std::string> lines{ AppName, "" };
            if (busy)
            {
                wrap(lines, "Preparing the files from your earth.qrc.", "", most);
                wrap(lines, "This is only needed once.", "", most);
                lines.push_back("");
                const std::string step = preparation->step();
                wrap(lines, step.empty() ? "Starting" : "Step " + step, "", most);
            }
            else
            {
                if (!problem.empty()) { wrap(lines, problem, "!", most); lines.push_back(""); }
                wrap(lines, "Choose earth.qrc from your own PS3 firmware in the settings of this add-on:", "", most);
                lines.push_back("");
                wrap(lines, "Settings > Add-ons > My add-ons > Look and feel > Visualization > PS3 Earth > Configure", "", most);
            }
            if (lines == shown && !resized) continue;
            shown = overlay.lines = lines;
            overlay.top = std::floor(overlay.height * 0.2f);   // Kodi writes its own along the top and the bottom
            SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
            overlay.draw(cmd, canvas.target, -1, true);
            canvas.read(cmd, picture);
            publish(picture);
        }
    }

    void draw()
    {
        Settings now;
        Gpu gpu;
        gpu.init("vulkan", false);   // only its shaders come with the add-on
        Canvas canvas(gpu);
        if ((preparation->running() || !exists(root + pack::LastFile)) && !getFiles(gpu, canvas)) return;

        Scene scene(gpu);
        scene.init(Canvas::Format);
        State state;
        { std::lock_guard lock(mutex); wanted = true; now = settings; }
        state.shuffle = place.shuffle;
        if (now.random && !place.shuffle && !place.flight) { state.setRandom(true); state.start(); }
        else { state.play(place.flight ? State::Path : State::Show, place.shot); state.time = place.time; }
        Picture picture;
        bool cut = true;
        float light = 0;   // on top of the fading that the show does itself; from black, also after Kodi loaded this again
        Uint64 last = SDL_GetTicksNS();
        for (;;)
        {
            int move = 0, wide = 0, high = 0;
            bool change = false, leave = false;
            float ending = 0;
            Engine::Show show;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&] { return quitting || wanted; });
                if (quitting) return;
                wanted = false;
                now = settings;
                std::swap(move, steps);
                std::swap(change, changeShow);
                show = what;
                leave = leaving;
                ending = remaining;
                wide = width; high = height;
            }
            SDL_Event e;
            while (SDL_PollEvent(&e)) {}

            if (canvas.fit(wide, high, now.maxHeight)) cut = true;

            state.setRandom(now.random);
            if (change && show == Engine::Show::Flight) state.play(State::Path);
            else if (change) state.start();
            else if (move != 0 && state.mode == State::Show) state.play(State::Show, State::after(state.shot, move, state.shuffle));
            if (change || move != 0) { cut = true; light = 1; }

            scene.showMoon = now.moon;
            scene.starBrightness = now.stars;
            const Uint64 time = SDL_GetTicksNS();
            const float dt = std::min(0.1f, (time - last) * 1e-9f);
            last = time;
            if (state.advance(dt)) cut = true;
            const bool shots = state.mode == State::Show;
            if (leave && (!shots || light * state.fade() <= 0))   // it is black now
            {
                if (shots) { state.next(); cut = true; light = 1; }
                std::lock_guard lock(mutex);
                leaving = leave = false;
                remaining = 1e9f;   // that was the last track
            }
            else if (leave) light = std::max(0.0f, light - dt / 0.5f);
            else
            {
                // Black for the last moment of the track. Back slowly if the user goes back in it.
                const float most = shots ? std::clamp((ending - 0.3f) / 2, 0.0f, 1.0f) : 1;
                light = std::min(most, light + dt);
            }
            place = { state.mode == State::Path, state.shot, state.time, state.shuffle };
            scene.fade = state.fade() * light;
            const View view = state.view();
            if (scene.setLook(state.look())) cut = true;
            if (cut) { scene.settle(view, canvas.w, canvas.h); cut = false; }

            SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
            scene.draw(cmd, view, canvas.w, canvas.h, canvas.target, dt);
            scene.exposure.submit(cmd);

            cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
            canvas.read(cmd, picture);
            publish(picture);
        }
    }

    void work()
    {
        SDL_SetMainReady();
        SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
        bool started = false;
        for (;;)
        {
            std::string tried;
            {
                std::lock_guard lock(mutex);
                if (quitting) break;
                tried = settings.qrc;
            }
            try
            {
                if (!started) { check(SDL_Init(SDL_INIT_VIDEO)); started = true; }
                draw();
            }
            catch (const std::exception& e)
            {
                std::unique_lock lock(mutex);
                trouble = e.what();
                wake.wait(lock, [&] { return quitting || settings.qrc != tried; });   // until another file is chosen
                wanted = true;
            }
        }
        if (started) SDL_Quit();
    }
};

Engine::Engine(const std::string& own, const std::string& user) : p(std::make_unique<Private>())
{
    ownRoot = own + "data/";
    root = user + "data/";
    p->setup = own + "setup/";
    p->preparation = std::make_unique<Preparation>(user + "prepare.log");
}

Engine::~Engine() { stop(); }

void Engine::start(int w, int h, const Settings& settings)
{
    stop();
    p->width = w; p->height = h;
    p->settings = settings;
    p->quitting = p->ready = false;
    p->wanted = true;
    p->trouble.clear();
    p->thread = std::thread([this] { p->work(); });
}

void Engine::stop()
{
    {
        std::lock_guard lock(p->mutex);
        p->quitting = true;
        p->wake.notify_all();
    }
    if (p->thread.joinable()) p->thread.join();
}

void Engine::set(const Settings& settings)
{
    std::lock_guard lock(p->mutex);
    p->settings = settings;
    p->wake.notify_all();
}

void Engine::step(int shots)
{
    std::lock_guard lock(p->mutex);
    p->steps += shots;
}

void Engine::show(Show what)
{
    std::lock_guard lock(p->mutex);
    p->what = what;
    p->changeShow = true;
}

Engine::Show Engine::showing() const
{
    std::lock_guard lock(p->mutex);
    return p->what;
}

void Engine::nextTrack()
{
    std::lock_guard lock(p->mutex);
    p->leaving = true;
}

void Engine::left(float seconds)
{
    std::lock_guard lock(p->mutex);
    p->remaining = seconds;
}

Place Engine::place() const
{
    Place now = p->place;
    const int steps = p->steps + p->leaving;
    if (steps != 0 && !now.flight) { now.shot = State::after(now.shot, steps, now.shuffle); now.time = 0; }   // asked for just before stopping
    return now;
}

void Engine::go(const Place& to)
{
    p->place = to;
    p->what = to.flight ? Show::Flight : Show::Shots;
}

bool Engine::take(Picture& picture)
{
    std::lock_guard lock(p->mutex);
    if (!p->ready) return false;
    std::swap(picture, p->newest);
    p->ready = false;
    p->wanted = true;
    p->wake.notify_all();
    return true;
}

std::string Engine::problem()
{
    std::lock_guard lock(p->mutex);
    std::string text;
    text.swap(p->trouble);
    return text;
}
