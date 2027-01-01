// The version for headsets, through OpenXR: Earth in depth all around, and a panel with buttons for the controllers.
// Included by main.cpp when it is built with EARTH_VR. SDL makes the OpenXR instance together with the GPU device.

#pragma once

#include <fstream>

#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   // OpenXR's structures begin with their type, and the rest is 0

namespace headset
{
#define EARTH_XR_FUNCTIONS(X) \
    X(xrResultToString) X(xrEnumerateViewConfigurationViews) X(xrCreateReferenceSpace) X(xrCreateActionSpace) X(xrDestroySpace) \
    X(xrDestroySession) X(xrPollEvent) X(xrBeginSession) X(xrEndSession) X(xrRequestExitSession) X(xrWaitFrame) X(xrBeginFrame) \
    X(xrEndFrame) X(xrLocateViews) X(xrLocateSpace) X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage) X(xrReleaseSwapchainImage) \
    X(xrStringToPath) X(xrCreateActionSet) X(xrCreateAction) X(xrSuggestInteractionProfileBindings) X(xrAttachSessionActionSets) \
    X(xrSyncActions) X(xrGetActionStateBoolean) X(xrGetActionStateVector2f) X(xrGetActionStatePose)

// Extensions of OpenXR that are used when the headset has them.
struct Extensions
{
    std::vector<const char*> names;
    bool performance = false, pico = false, refresh = false;

    void find()
    {
        check(SDL_OpenXR_LoadLibrary());
        PFN_xrEnumerateInstanceExtensionProperties list = nullptr;
        SDL_OpenXR_GetXrGetInstanceProcAddr()(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_xrVoidFunction*>(&list));
        Uint32 count = 0;
        if (!list || XR_FAILED(list(nullptr, 0, &count, nullptr))) return;
        std::vector<XrExtensionProperties> all(count, { XR_TYPE_EXTENSION_PROPERTIES, nullptr, {}, 0 });
        if (XR_FAILED(list(nullptr, count, &count, all.data()))) return;
        auto use = [&](const char* name)
        {
            for (const auto& e : all) if (std::strcmp(e.extensionName, name) == 0) { names.push_back(name); return true; }
            return false;
        };
        performance = use(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
        pico = use(XR_BD_CONTROLLER_INTERACTION_EXTENSION_NAME);
        refresh = use(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    }
};

// What the user chose on the panel, kept in a file.
struct Settings
{
    int refresh = 0;        // Hz, 0 for the usual, 72
    int scale = 0;          // percent of the size that the headset recommends, 0 for the usual, 125
    int smoothing = -1;     // of jagged edges, from 0 to 2, or -1 for the usual, 0
    bool counter = false;   // shows the frame rate
    bool moon = false;      // shows the moon
    bool random = false;    // the shots in a random order
    int invert = 0;         // the sticks: 1 and 2 for the left one's x and y, 4 and 8 for the right one's

    static std::string file() { return root + "vr_settings.txt"; }

    // Those that were given when the app was started count more.
    void load()
    {
        std::ifstream in(file());
        std::string name;
        for (int value; in >> name >> value;)
        {
            if (name == "refresh" && !refresh) refresh = std::clamp(value, 0, 1000);
            if (name == "scale" && !scale) scale = std::clamp(value, 30, 150);
            if (name == "smoothing" && smoothing < 0) smoothing = std::clamp(value, 0, 2);
            if (name == "counter" && value) counter = true;
            if (name == "moon" && value) moon = true;
            if (name == "random" && value) random = true;
            if (name == "inverted") invert = value & 15;   // "invert" was for sticks that went the other way sideways
        }
        if (!refresh) refresh = 72;   // if the headset has it
        if (!scale) scale = 125;
        if (smoothing < 0) smoothing = 0;
    }
    void save() const
    {
        std::ofstream out(file());
        out << "refresh " << refresh << "\nscale " << scale << "\nsmoothing " << smoothing << "\ncounter " << int(counter) << "\nmoon " << int(moon) << "\nrandom " << int(random) << "\ninverted " << invert << "\n";
        if (!out.flush()) SDL_Log("headset: the settings could not be saved");
    }
};

class Session
{
public:
    static constexpr SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    static constexpr float PanelWide = 1.2f, PanelHigh = 0.6f;   // metres
    static constexpr int PanelW = 1080, PanelH = 540;
    static constexpr int CounterW = 560, CounterH = 96;          // its letters are as large as on the panel

    std::vector<int> rates;     // the refresh rates that the headset offers, in Hz; none if it does not say
    int rate = 0;               // the one in use, or 0

    int w = 0, h = 0;           // the picture of each eye
    bool running = false;       // the headset wants pictures
    bool quit = false;
    bool focused = false;       // the controllers are ours
    Pose panel;                 // where the panel is

    // The controllers, renewed by input(). A hand is 0 for the left and 1 for the right.
    struct Hand { bool there = false, trigger = false, pulled = false; Pose aim; float x = 0, y = 0; } hands[2];
    bool next = false, menu = false;   // a button was pressed just now


    Session(Gpu& g, const Extensions& extensions, const Settings& settings) : gpu(g)
    {
        const auto get = SDL_OpenXR_GetXrGetInstanceProcAddr();
#define X(name) if (XR_FAILED(get(gpu.xr, #name, reinterpret_cast<PFN_xrVoidFunction*>(&name)))) throw std::runtime_error("OpenXR has no " #name);
        EARTH_XR_FUNCTIONS(X)
#undef X
        XrSessionCreateInfo info{ XR_TYPE_SESSION_CREATE_INFO };
        test(SDL_CreateGPUXRSession(gpu.device, &info, &session), "no session with the headset");
        XrReferenceSpaceCreateInfo space{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;   // starts where the head is; the headset can recentre it
        space.poseInReferenceSpace.orientation.w = 1;
        test(xrCreateReferenceSpace(session, &space, &room), "no reference space");
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;    // moves with the head
        test(xrCreateReferenceSpace(session, &space, &head), "no reference space for the head");

        Uint32 count = 0;
        XrViewConfigurationView both[2] = { { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW } };
        test(xrEnumerateViewConfigurationViews(gpu.xr, gpu.xrSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, both), "no view for two eyes");
        size = both[0];
        int formats = 0;
        SDL_GPUTextureFormat* all = check(SDL_GetGPUXRSwapchainFormats(gpu.device, session, &formats));
        const bool found = std::find(all, all + formats, Format) != all + formats;
        SDL_free(all);
        if (!found) throw std::runtime_error("the headset does not take pictures in sRGB");
        setScale(settings.scale);
        create(menuImages, PanelW, PanelH);
        create(counterImages, CounterW, CounterH);

        makeActions(extensions);
        if (extensions.performance)
            get(gpu.xr, "xrPerfSettingsSetPerformanceLevelEXT", reinterpret_cast<PFN_xrVoidFunction*>(&setLevel));
        if (extensions.refresh) findRates(settings.refresh);
    }

    // In percent of the recommended size, as far as the headset allows. Only between end() and begin(). True if the size changed.
    bool setScale(int percent)
    {
        const int wide = int(std::min(size.recommendedImageRectWidth * percent / 100, size.maxImageRectWidth)) / 8 * 8;
        const int high = int(std::min(size.recommendedImageRectHeight * percent / 100, size.maxImageRectHeight)) / 8 * 8;
        if (wide == w && high == h) return false;
        for (Images& i : eyes)
        {
            if (i.chain) SDL_DestroyGPUXRSwapchain(gpu.device, i.chain, i.textures);   // waits for the GPU
            i = {};
        }
        w = wide; h = high;
        for (Images& i : eyes) create(i, w, h);
        SDL_Log("headset: %ux%u recommended, drawing %dx%d for each eye", size.recommendedImageRectWidth, size.recommendedImageRectHeight, w, h);
        return true;
    }

    // One of rates. The headset may take a moment, or refuse; rate then stays as it is.
    void setRate(int wanted)
    {
        if (std::find(rates.begin(), rates.end(), wanted) == rates.end()) return;
        wantedRate = wanted;
        const XrResult r = requestRate(session, exactRates[std::find(rates.begin(), rates.end(), wanted) - rates.begin()]);
        if (XR_FAILED(r)) SDL_Log("headset: no %d Hz (%d)", wanted, int(r));
    }

    ~Session()
    {
        SDL_WaitForGPUIdle(gpu.device);
        for (SDL_GPUFence* f : fences) SDL_ReleaseGPUFence(gpu.device, f);
        for (Images* i : { &eyes[0], &eyes[1], &menuImages, &counterImages }) if (i->chain) SDL_DestroyGPUXRSwapchain(gpu.device, i->chain, i->textures);
        for (XrSpace s : { aimSpaces[0], aimSpaces[1], head, room }) if (s) xrDestroySpace(s);
        if (session) xrDestroySession(session);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void events()
    {
        XrEventDataBuffer e{ XR_TYPE_EVENT_DATA_BUFFER };
        for (; xrPollEvent(gpu.xr, &e) == XR_SUCCESS; e = { XR_TYPE_EVENT_DATA_BUFFER })
        {
            if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) quit = true;
            if (e.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB)
            {
                rate = int(reinterpret_cast<XrEventDataDisplayRefreshRateChangedFB&>(e).toDisplayRefreshRate + 0.5f);
                SDL_Log("headset: now %d Hz", rate);
            }
            if (e.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
            const XrSessionState state = reinterpret_cast<XrEventDataSessionStateChanged&>(e).state;
            SDL_Log("headset: state %d", int(state));
            focused = state == XR_SESSION_STATE_FOCUSED;
            if (state == XR_SESSION_STATE_READY)
            {
                XrSessionBeginInfo begin{ XR_TYPE_SESSION_BEGIN_INFO };
                begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                test(xrBeginSession(session, &begin), "the session does not begin");
                running = true;
                if (wantedRate) setRate(wantedRate);
                if (setLevel)
                {
                    setLevel(session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
                    setLevel(session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT);
                }
            }
            else if (state == XR_SESSION_STATE_STOPPING) { running = false; test(xrEndSession(session), "the session does not end"); }
            else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) quit = true;
        }
    }

    void leave() { if (running) xrRequestExitSession(session); else quit = true; }

    // Waits for the next picture. Call end() afterwards in any case. False if there is nothing to draw.
    bool begin()
    {
        frame = { XR_TYPE_FRAME_STATE };
        test(xrWaitFrame(session, nullptr, &frame), "waiting for a picture failed");
        test(xrBeginFrame(session, nullptr), "beginning a picture failed");
        seconds = before && frame.predictedDisplayTime > before ? std::min(0.1f, (frame.predictedDisplayTime - before) * 1e-9f) : 0;
        before = frame.predictedDisplayTime;
        sceneDrawn = panelDrawn = counterDrawn = false;
        if (!frame.shouldRender) return false;
        XrViewLocateInfo where{ XR_TYPE_VIEW_LOCATE_INFO };
        where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        where.displayTime = frame.predictedDisplayTime;
        where.space = room;
        XrViewState state{ XR_TYPE_VIEW_STATE };
        Uint32 count = 0;
        test(xrLocateViews(session, &where, &state, 2, &count, views), "the eyes cannot be located");
        if (!(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) return false;
        for (int i = 0; i < 2; i++)
        {
            const XrFovf& f = views[i].fov;
            seen[i] = { pose(views[i].pose), { std::tan(f.angleLeft), std::tan(f.angleRight), std::tan(f.angleDown), std::tan(f.angleUp) } };
        }
        return true;
    }

    float seconds = 0;   // since the picture before
    Eye seen[2];

    // Draw on these between begin() and submitted().
    void eyeTargets(SDL_GPUTexture* (&targets)[2])
    {
        for (int i = 0; i < 2; i++) targets[i] = acquire(eyes[i]);
        sceneDrawn = true;
    }
    SDL_GPUTexture* panelTarget() { panelDrawn = true; return acquire(menuImages); }
    SDL_GPUTexture* counterTarget() { counterDrawn = true; return acquire(counterImages); }

    // Call when what was drawn has been sent to the GPU.
    void submitted()
    {
        for (Images* i : { &eyes[0], &eyes[1], &menuImages, &counterImages }) release(*i);
        // Without a window SDL does not wait for the GPU. If that is too slow, pictures would pile up until the memory is full.
        SDL_GPUCommandBuffer* last = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        fences.push_back(check(SDL_SubmitGPUCommandBufferAndAcquireFence(last)));
        if (fences.size() <= 2) return;
        const bool done = SDL_WaitForGPUFences(gpu.device, true, &fences[0], 1);
        SDL_ReleaseGPUFence(gpu.device, fences[0]);
        fences.erase(fences.begin());
        check(done);
    }

    void end()
    {
        XrCompositionLayerProjectionView parts[2];
        for (int i = 0; i < 2; i++)
        {
            parts[i] = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW };
            parts[i].pose = views[i].pose;
            parts[i].fov = views[i].fov;
            parts[i].subImage.swapchain = eyes[i].chain;
            parts[i].subImage.imageRect.extent = { w, h };
        }
        XrCompositionLayerProjection scene{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
        scene.space = room;
        scene.viewCount = 2;
        scene.views = parts;
        XrCompositionLayerQuad quad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
        quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        quad.space = room;
        quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        quad.subImage.swapchain = menuImages.chain;
        quad.subImage.imageRect.extent = { PanelW, PanelH };
        quad.pose = { { panel.x, panel.y, panel.z, panel.w }, { panel.at.x, panel.at.y, panel.at.z } };
        quad.size = { PanelWide, PanelHigh };
        XrCompositionLayerQuad small = quad;   // the frame rate, at the top of what the user sees
        small.space = head;
        small.subImage.swapchain = counterImages.chain;
        small.subImage.imageRect.extent = { CounterW, CounterH };
        small.pose = { { 0, 0, 0, 1 }, { 0, 0.5f, -1.5f } };
        small.size = { PanelWide * CounterW / PanelW / 2, PanelWide * CounterH / PanelW / 2 };
        const XrCompositionLayerBaseHeader* layers[3];
        XrFrameEndInfo info{ XR_TYPE_FRAME_END_INFO };
        if (sceneDrawn) layers[info.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&scene);
        if (panelDrawn) layers[info.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
        if (counterDrawn) layers[info.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&small);
        info.displayTime = frame.predictedDisplayTime;
        info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        info.layers = layers;
        test(xrEndFrame(session, &info), "showing a picture failed");
    }

    // Puts the panel in front of the head, a little below, facing it.
    void placePanel()
    {
        const Vec3 forward = seen[0].pose.turn({ 0, 0, -1 }), head = (seen[0].pose.at + seen[1].pose.at) * 0.5f;
        const float turn = std::atan2(-forward.x, -forward.z) / 2, tilt = -0.25f / 2;   // half angles; tilted to face up a little
        const float sy = std::sin(turn), cy = std::cos(turn), sx = std::sin(tilt), cx = std::cos(tilt);
        panel.x = cy * sx; panel.y = sy * cx; panel.z = -sy * sx; panel.w = cy * cx;
        panel.at = head + Vec3{ -1.5f * std::sin(2 * turn), -0.4f, -1.5f * std::cos(2 * turn) };
    }

    // Where a hand points on the panel, from 0 to 1 when it is on it. False if it points away from it.
    bool point(const Hand& hand, float& x, float& y) const
    {
        if (!hand.there) return false;
        const Vec3 from = panel.turnBack(hand.aim.at - panel.at), to = panel.turnBack(hand.aim.turn({ 0, 0, -1 }));
        if (to.z > -0.01f || from.z < 0) return false;
        const Vec3 hit = from + to * (from.z / -to.z);
        x = hit.x / PanelWide + 0.5f; y = 0.5f - hit.y / PanelHigh;
        return true;
    }

    void input()
    {
        next = menu = false;
        XrActiveActionSet active{ actions, XR_NULL_PATH };
        XrActionsSyncInfo sync{ XR_TYPE_ACTIONS_SYNC_INFO };
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &active;
        const bool ours = focused && xrSyncActions(session, &sync) == XR_SUCCESS;
        for (int i = 0; i < 2; i++)
        {
            Hand& hand = hands[i];
            const bool held = hand.pulled;
            const Pose last = hand.aim;
            hand = {};
            if (!ours) continue;
            hand.aim = last;
            auto button = [&](XrAction action)
            {
                XrActionStateGetInfo info{ XR_TYPE_ACTION_STATE_GET_INFO, nullptr, action, handPaths[i] };
                XrActionStateBoolean state{ XR_TYPE_ACTION_STATE_BOOLEAN };
                return XR_SUCCEEDED(xrGetActionStateBoolean(session, &info, &state)) && state.isActive ? state : XrActionStateBoolean{ XR_TYPE_ACTION_STATE_BOOLEAN };
            };
            hand.pulled = button(trigger).currentState;
            hand.trigger = hand.pulled && !held;
            const auto n = button(nextButton), m = button(menuButton);
            next |= n.changedSinceLastSync && n.currentState;
            menu |= m.changedSinceLastSync && m.currentState;
            XrActionStateGetInfo info{ XR_TYPE_ACTION_STATE_GET_INFO, nullptr, stick, handPaths[i] };
            XrActionStateVector2f moved{ XR_TYPE_ACTION_STATE_VECTOR2F };
            if (XR_SUCCEEDED(xrGetActionStateVector2f(session, &info, &moved)) && moved.isActive)
            {
                auto useful = [](float a) { return std::fabs(a) < 0.15f ? 0 : (a - std::copysign(0.15f, a)) / 0.85f; };   // it never rests exactly at 0
                hand.x = useful(moved.currentState.x); hand.y = useful(moved.currentState.y);
            }
            XrSpaceLocation location{ XR_TYPE_SPACE_LOCATION };
            const XrSpaceLocationFlags both = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            if (XR_SUCCEEDED(xrLocateSpace(aimSpaces[i], room, frame.predictedDisplayTime, &location)) && (location.locationFlags & both) == both)
            {
                hand.there = true;
                hand.aim = pose(location.pose);
            }
        }
    }

private:
    struct Images { XrSwapchain chain = XR_NULL_HANDLE; SDL_GPUTexture** textures = nullptr; bool acquired = false; };

    Gpu& gpu;
    XrSession session = XR_NULL_HANDLE;
    XrSpace room = XR_NULL_HANDLE, head = XR_NULL_HANDLE, aimSpaces[2] = {};
    XrViewConfigurationView size{ XR_TYPE_VIEW_CONFIGURATION_VIEW };   // what the headset recommends and allows
    Images eyes[2], menuImages, counterImages;
    XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    XrFrameState frame{ XR_TYPE_FRAME_STATE };
    XrTime before = 0;
    std::vector<SDL_GPUFence*> fences;   // of the pictures that may not be finished yet
    bool sceneDrawn = false, panelDrawn = false, counterDrawn = false;
    int wantedRate = 0;
    std::vector<float> exactRates;       // of rates
    XrActionSet actions = XR_NULL_HANDLE;
    XrAction aim = XR_NULL_HANDLE, trigger = XR_NULL_HANDLE, nextButton = XR_NULL_HANDLE, menuButton = XR_NULL_HANDLE, stick = XR_NULL_HANDLE;
    XrPath handPaths[2] = {};
    PFN_xrPerfSettingsSetPerformanceLevelEXT setLevel = nullptr;
    PFN_xrRequestDisplayRefreshRateFB requestRate = nullptr;
#define X(name) PFN_##name name = nullptr;
    EARTH_XR_FUNCTIONS(X)
#undef X

    static Pose pose(const XrPosef& p) { return { { p.position.x, p.position.y, p.position.z }, p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w }; }

    void test(XrResult r, const char* problem)
    {
        if (XR_SUCCEEDED(r)) return;
        char name[XR_MAX_RESULT_STRING_SIZE] = "";
        xrResultToString(gpu.xr, r, name);
        throw std::runtime_error(std::string(problem) + ": " + name);
    }

    void findRates(int wanted)
    {
        const auto get = SDL_OpenXR_GetXrGetInstanceProcAddr();
        PFN_xrEnumerateDisplayRefreshRatesFB list = nullptr;
        PFN_xrGetDisplayRefreshRateFB current = nullptr;
        get(gpu.xr, "xrEnumerateDisplayRefreshRatesFB", reinterpret_cast<PFN_xrVoidFunction*>(&list));
        get(gpu.xr, "xrGetDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction*>(&current));
        get(gpu.xr, "xrRequestDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction*>(&requestRate));
        Uint32 count = 0;
        if (!list || !current || !requestRate || XR_FAILED(list(session, 0, &count, nullptr))) return;
        exactRates.resize(count);
        if (XR_FAILED(list(session, count, &count, exactRates.data()))) count = 0;
        exactRates.resize(count);
        std::sort(exactRates.begin(), exactRates.end());
        std::string all;
        for (float r : exactRates) { rates.push_back(int(r + 0.5f)); all += " " + std::to_string(rates.back()); }
        float now = 0;
        if (XR_SUCCEEDED(current(session, &now))) rate = int(now + 0.5f);
        SDL_Log("headset: %d Hz, and it offers%s", rate, all.c_str());
        if (std::find(rates.begin(), rates.end(), wanted) != rates.end()) wantedRate = wanted;   // asked for when the session begins
    }

    void create(Images& images, int wide, int high)
    {
        XrSwapchainCreateInfo i{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
        i.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        i.sampleCount = i.faceCount = i.arraySize = i.mipCount = 1;
        i.width = wide; i.height = high;
        test(SDL_CreateGPUXRSwapchain(gpu.device, session, &i, Format, &images.chain, &images.textures), "no pictures for the headset");
    }

    SDL_GPUTexture* acquire(Images& images)
    {
        Uint32 index = 0;
        test(xrAcquireSwapchainImage(images.chain, nullptr, &index), "no picture to draw on");
        images.acquired = true;
        XrSwapchainImageWaitInfo wait{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
        wait.timeout = XR_INFINITE_DURATION;
        test(xrWaitSwapchainImage(images.chain, &wait), "waiting for a picture to draw on failed");
        return images.textures[index];
    }

    void release(Images& images)
    {
        if (!images.acquired) return;
        images.acquired = false;
        test(xrReleaseSwapchainImage(images.chain, nullptr), "a picture cannot be handed over");
    }

    XrPath path(const std::string& text)
    {
        XrPath p = XR_NULL_PATH;
        test(xrStringToPath(gpu.xr, text.c_str(), &p), text.c_str());
        return p;
    }

    void makeActions(const Extensions& extensions)
    {
        handPaths[0] = path("/user/hand/left");
        handPaths[1] = path("/user/hand/right");
        XrActionSetCreateInfo set{ XR_TYPE_ACTION_SET_CREATE_INFO };
        SDL_strlcpy(set.actionSetName, "earth", sizeof(set.actionSetName));
        SDL_strlcpy(set.localizedActionSetName, "Earth", sizeof(set.localizedActionSetName));
        test(xrCreateActionSet(gpu.xr, &set, &actions), "no controls");
        auto make = [&](XrAction& action, const char* name, const char* shown, XrActionType type)
        {
            XrActionCreateInfo i{ XR_TYPE_ACTION_CREATE_INFO };
            SDL_strlcpy(i.actionName, name, sizeof(i.actionName));
            SDL_strlcpy(i.localizedActionName, shown, sizeof(i.localizedActionName));
            i.actionType = type;
            i.countSubactionPaths = 2;
            i.subactionPaths = handPaths;
            test(xrCreateAction(actions, &i, &action), name);
        };
        make(aim, "aim", "Point", XR_ACTION_TYPE_POSE_INPUT);
        make(trigger, "press", "Press a button on the panel", XR_ACTION_TYPE_BOOLEAN_INPUT);
        make(nextButton, "next", "Next shot", XR_ACTION_TYPE_BOOLEAN_INPUT);
        make(menuButton, "menu", "Show or hide the panel", XR_ACTION_TYPE_BOOLEAN_INPUT);
        make(stick, "move", "Move Earth", XR_ACTION_TYPE_VECTOR2F_INPUT);

        auto suggest = [&](const char* controller, const std::vector<std::pair<XrAction, const char*>>& where)
        {
            std::vector<XrActionSuggestedBinding> all;
            for (const auto& b : where) all.push_back({ b.first, path(b.second) });
            XrInteractionProfileSuggestedBinding s{ XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
            s.interactionProfile = path(controller);
            s.countSuggestedBindings = Uint32(all.size());
            s.suggestedBindings = all.data();
            const XrResult r = xrSuggestInteractionProfileBindings(gpu.xr, &s);
            if (XR_FAILED(r)) SDL_Log("headset: no controls for %s (%d)", controller, int(r));
        };
        const std::vector<std::pair<XrAction, const char*>> touch = {
            { aim, "/user/hand/left/input/aim/pose" }, { aim, "/user/hand/right/input/aim/pose" },
            { trigger, "/user/hand/left/input/trigger/value" }, { trigger, "/user/hand/right/input/trigger/value" },
            { stick, "/user/hand/left/input/thumbstick" }, { stick, "/user/hand/right/input/thumbstick" },
            { nextButton, "/user/hand/left/input/x/click" }, { nextButton, "/user/hand/right/input/a/click" },
            { menuButton, "/user/hand/left/input/y/click" }, { menuButton, "/user/hand/right/input/b/click" } };
        suggest("/interaction_profiles/oculus/touch_controller", touch);
        if (extensions.pico)
        {
            suggest("/interaction_profiles/bytedance/pico_neo3_controller", touch);
            suggest("/interaction_profiles/bytedance/pico4_controller", touch);
        }
        suggest("/interaction_profiles/khr/simple_controller", {
            { aim, "/user/hand/left/input/aim/pose" }, { aim, "/user/hand/right/input/aim/pose" },
            { trigger, "/user/hand/left/input/select/click" }, { trigger, "/user/hand/right/input/select/click" },
            { menuButton, "/user/hand/left/input/menu/click" }, { menuButton, "/user/hand/right/input/menu/click" } });
        XrSessionActionSetsAttachInfo attach{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
        attach.countActionSets = 1;
        attach.actionSets = &actions;
        test(xrAttachSessionActionSets(session, &attach), "the controls cannot be used");
        for (int i = 0; i < 2; i++)
        {
            XrActionSpaceCreateInfo s{ XR_TYPE_ACTION_SPACE_CREATE_INFO };
            s.action = aim;
            s.subactionPath = handPaths[i];
            s.poseInActionSpace.orientation.w = 1;
            test(xrCreateActionSpace(session, &s, &aimSpaces[i]), "no pointer");
        }
    }
};

// start plays the first shot once the files are there.
void run(Gpu& gpu, Scene& scene, State& state, const Extensions& extensions, Settings settings, const std::function<void()>& start)
{
    settings.load();
    state.setRandom(settings.random);

    Session xr(gpu, extensions, settings);
    Overlay overlay(gpu, Session::Format);
    overlay.linear = true;
    overlay.backdrop = { 0.0008f, 0.0016f, 0.005f, 0.8f };
    overlay.resize(Session::PanelW, Session::PanelH);
    Overlay counter(gpu, Session::Format);
    counter.linear = true;
    counter.backdrop = { 0, 0, 0, 0.5f };
    counter.resize(Session::CounterW, Session::CounterH, 140, 24);
    counter.top = 8;
    static Uint32 chosen = SDL_RegisterEvents(1);
    enum { Show, Next, Path, Free, Sun, Pause, Choose, Options, Back, Quit, Counter, Moon, Random, Sticks, Invert = 100, Refresh = 1000, Scale = 2000, Smooth = 3000 };   // the last four plus a value
    enum { Setup, Loading, Playing } stage = exists(root + pack::LastFile) ? Loading : Setup;
    bool visible = true, placed = false, waiting = false, cut = true, options = false, sticks = false, moveSun = false;   // options: the panel shows the settings; sticks: those of the sticks; moveSun: the sticks move the sun, not the view
    int hand = 1, pressed = -1, rate = 0, frames = 0, loading = 0;
    float shown = 0, untilCheck = 0, counted = 0;   // seconds
    std::string problem;
    SDL_FPoint cursor{ -1, -1 };
    const std::string copied = std::string(SDL_GetAndroidExternalStoragePath() ? SDL_GetAndroidExternalStoragePath() : "") + "/" + PackName;

    while (!xr.quit)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_EVENT_QUIT) xr.leave();
            else if (e.type == chosen)
            {
                waiting = false;
                if (e.user.data1)
                {
                    try { pack::unpack(static_cast<const char*>(e.user.data1), root); stage = Loading; }
                    catch (const std::exception& error) { problem = error.what(); }
                }
                else if (e.user.code) problem = "This headset has no file chooser. Copy the file over USB instead.";
                SDL_free(e.user.data1);
            }
        }
        xr.events();
        if (xr.quit) break;
        if (!xr.running) { SDL_Delay(20); continue; }
        if (xr.setScale(settings.scale)) cut = true;
        scene.setSmoothing(settings.smoothing);

        if (!xr.begin()) { xr.end(); continue; }
        const float dt = xr.seconds;
        xr.input();
        if (!placed) { xr.placePanel(); placed = true; }

        // ---- the panel ----
        int tapped = -1;
        for (int i = 0; i < 2; i++) if (xr.hands[i].trigger) hand = i;
        if (!xr.hands[hand].there && xr.hands[1 - hand].there) hand = 1 - hand;
        cursor = { -1, -1 };
        float x = 0, y = 0;
        const bool pointing = visible && xr.point(xr.hands[hand], x, y), on = pointing && x > 0 && x < 1 && y > 0 && y < 1;
        if (pointing) cursor = { std::clamp(x, 0.0f, 1.0f), std::clamp(y, 0.0f, 1.0f) };   // stays at the edge, so that it is easy to find
        if (xr.hands[hand].trigger)
        {
            if (!visible) { visible = true; shown = 0; xr.placePanel(); }
            else if (on) pressed = overlay.at(x, y);
        }
        if (!xr.hands[hand].pulled)
        {
            if (pressed >= 0 && on && overlay.at(x, y) == pressed) tapped = pressed;
            pressed = -1;
        }
        if (xr.menu && stage == Playing) { visible = !visible; shown = 0; if (visible) xr.placePanel(); }
        shown = on ? 0 : shown + dt;
        if (stage == Playing && shown > 8) visible = false;
        if (stage != Playing) visible = true;

        // ---- what it does ----
        if (stage == Setup)
        {
            untilCheck -= dt;
            if (untilCheck <= 0)
            {
                untilCheck = 2;
                if (exists(copied)) try { pack::unpack(copied, root); stage = Loading; } catch (const std::exception& error) { problem = error.what(); }   // or it is still being copied
            }
            if (tapped == Choose && !waiting)
            {
                waiting = true;
                problem.clear();
                SDL_ShowOpenFileDialog(fileChosen, &chosen, nullptr, nullptr, 0, nullptr, false);
            }
        }
        if (stage == Playing)
        {
            if (tapped == Show) { state.start(); state.spin = cut = true; }
            if (tapped == Next || xr.next) { state.next(); state.spin = cut = true; }
            if (tapped == Path) { state.play(State::Path); state.spin = cut = true; }
            if (tapped == Free) { if (state.still) { state.leaveFree(); cut = true; } else state.goFree(); moveSun = false; }
            if (tapped == Sun) moveSun = !moveSun;
            if (tapped == Pause && !state.still) state.spin = !state.spin;
            if (tapped == Options) { options = true; sticks = false; }
            if (tapped == Sticks) sticks = true;
            if (tapped == Back) { if (sticks) sticks = false; else options = false; }
            const bool inverted = tapped >= Invert && tapped < Invert + 4;
            if (inverted) settings.invert ^= 1 << (tapped - Invert);
            if (tapped == Quit) xr.leave();
            if (tapped == Counter) settings.counter = !settings.counter;
            if (tapped == Moon) settings.moon = !settings.moon;
            scene.showMoon = settings.moon;
            if (tapped == Random) settings.random = !settings.random;
            state.setRandom(settings.random);
            if (tapped >= Smooth) settings.smoothing = tapped - Smooth;
            else if (tapped >= Scale) settings.scale = tapped - Scale;
            else if (tapped >= Refresh) { settings.refresh = tapped - Refresh; xr.setRate(settings.refresh); }
            if (tapped == Counter || tapped == Moon || tapped == Random || inverted || tapped >= Refresh) settings.save();
            const auto way = [&](int bit) { return settings.invert & bit ? -1.0f : 1.0f; };
            const SDL_FPoint left{ xr.hands[0].x * way(1), xr.hands[0].y * way(2) }, right{ xr.hands[1].x * way(4), xr.hands[1].y * way(8) };
            if (state.isFree() && moveSun) state.dragSun(-(left.x + right.x) * 40 * dt / 216, -(left.y + right.y) * 20 * dt / 72);   // either stick
            else if (state.isFree() && (left.x != 0 || left.y != 0 || right.x != 0 || right.y != 0))
            {
                state.drag((left.x + right.x) * 40 * dt / 86, right.y * 40 * dt / 86, false);
                state.zoom(std::pow(0.4f, left.y * dt));
            }
            if (state.advance(dt)) cut = true;
            scene.fade = state.fade();
            if (scene.setLook(state.look())) cut = true;
        }

        // ---- drawing ----
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        if (stage == Playing)
        {
            View seen[2], between;
            place(state.view(), xr.seen, seen, between);
            if (cut) scene.settle(between, xr.w, xr.h);
            cut = false;
            SDL_GPUTexture* targets[2];
            xr.eyeTargets(targets);
            scene.drawEyes(cmd, between, seen, xr.w, xr.h, targets, dt);
        }
        if (visible)
        {
            if (stage == Playing && options && sticks)
            {
                const auto on = [&](int i) { return (settings.invert >> i & 1) != 0; };
                overlay.setRows({ { "Left stick", { { Invert, "Invert X", {}, on(0) }, { Invert + 1, "Invert Y", {}, on(1) } } },
                                  { "Right stick", { { Invert + 2, "Invert X", {}, on(2) }, { Invert + 3, "Invert Y", {}, on(3) } } },
                                  { "", { { Back, "Back", {} } } } });
                overlay.lines = { "Sticks", "", "X is left and right, Y is up and down.", "Blue means inverted." };
            }
            else if (stage == Playing && options)
            {
                std::vector<Overlay::Row> rows;
                if (!xr.rates.empty())
                {
                    rows.push_back({ "Refresh rate, Hz", {} });
                    for (int r : xr.rates) rows.back().buttons.push_back({ Refresh + r, std::to_string(r), {}, r == xr.rate });
                }
                rows.push_back({ "Render scale", {} });
                for (int s : { 75, 100, 125, 150 }) rows.back().buttons.push_back({ Scale + s, std::to_string(s) + "%", {}, s == settings.scale });
                rows.push_back({ "Anti-aliasing", {} });
                for (int s : { 0, 1, 2 }) rows.back().buttons.push_back({ Smooth + s, s == 0 ? "Off" : s == 1 ? "FXAA" : "FXAA strong", {}, s == settings.smoothing });
                rows.push_back({ "Show", { { Counter, "Frame rate", {}, settings.counter }, { Moon, "Moon", {}, settings.moon }, { Random, "Random", {}, settings.random } } });
                rows.push_back({ "", { { Sticks, "Sticks", {} }, { Back, "Back", {} }, { Quit, "Quit", {} } } });
                overlay.setRows(rows);
                overlay.lines = { std::to_string(xr.w) + " x " + std::to_string(xr.h) + " for each eye, " + std::to_string(rate) + " frames per second",
                                  "If the picture stutters, choose less." };
            }
            else if (stage == Playing)
            {
                const bool free = state.isFree();
                std::pair<int, std::string> fifth{ Pause, state.spin ? "Pause" : "Play" };
                if (free) fifth = { Sun, moveSun ? "Move view" : "Move sun" };
                overlay.setButtons({ { Show, "30 Shots" }, { Path, "Flight" }, { Next, "Next" }, { Free, "Drag" }, fifth, { Options, "Settings" } }, free ? Free : -1);
                overlay.lines = { free && moveSun ? "Drag sun" : state.scene(), "", "Point here and pull the trigger to press a button.", "",
                                  "A or X: next shot", "B or Y: show or hide this panel", "",
                                  !free ? "Press Drag to move the view or the sun with the sticks" : moveSun ? "Either stick: move the sun" : "Left stick: zoom in and out, and go around sideways",
                                  free && !moveSun ? "Right stick: move around the Earth" : "" };
            }
            else if (stage == Setup)
            {
                overlay.setButtons({ { Choose, "Choose file" } });
                overlay.lines = { AppName, "", "This app needs files from your own PS3 firmware.", "", "1. On a Windows PC, right-click in this program and choose", "\"Save .dat file for Android/Linux/Mac/VR...\".",
                                  "2. Copy the file it saves to this headset.", "3. Choose that file here.", "", problem.empty() ? "" : "!" + problem };
            }
            else { overlay.setButtons({}); overlay.lines = { AppName, "", "", "Loading..." }; }
            overlay.cursor = cursor;
            overlay.draw(cmd, xr.panelTarget(), pressed, true);
        }
        if (stage == Playing && settings.counter)
        {
            counter.lines = { std::to_string(rate) + " fps" + (xr.rate ? " of " + std::to_string(xr.rate) : "") };
            counter.draw(cmd, xr.counterTarget(), -1, true);
        }
        scene.exposure.submit(cmd);
        xr.submitted();
        xr.end();

        if (stage == Loading && ++loading > 3)   // when the panel that says so can be seen
        {
            scene.init(Session::Format);
            state.distance = 2.4f;   // Earth looks smaller in a headset, which shows so much more around it
            start();
            stage = Playing;
            shown = 0;
            cut = true;
        }
        frames++;
        counted += dt;
        if (counted >= 1)
        {
            rate = int(frames / counted + 0.5f);
            if (measuring) SDL_Log("headset: %s, %d fps", state.scene().c_str(), rate);
            frames = 0; counted = 0;
        }
    }
}
}
