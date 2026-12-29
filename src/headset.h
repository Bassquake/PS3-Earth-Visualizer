// Where the eyes of someone with a headset are in the scene. Included by main.cpp after State.

#pragma once

namespace headset
{
// A position in metres, and a direction as a quaternion, in a room where x is right, y is up and z is backwards.
struct Pose
{
    Vec3 at{ 0, 0, 0 };
    float x = 0, y = 0, z = 0, w = 1;

    Vec3 turn(Vec3 v) const
    {
        const Vec3 q{ x, y, z }, t = cross(q, v) * 2;
        return v + t * w + cross(q, t);
    }
    Vec3 turnBack(Vec3 v) const { return Pose{ {}, -x, -y, -z, w }.turn(v); }
};

struct Eye { Pose pose; float edges[4]; };   // edges as in View

// Earth's surface is always about this many metres away, so the size of the world depends on how high the camera is. That way
// both eyes see it in depth from anywhere, and leaning to the side moves it by a natural amount.
constexpr float Near = 3;

// The scene as each eye sees it, and from between them, for a camera that stands where v does.
void place(const View& v, const Eye (&eyes)[2], View (&seen)[2], View& between)
{
    const float scale = std::max(0.02f, length(v.eye) - 1) / Near;
    const Vec3 forward = normalize(v.center - v.eye), right = normalize(cross(forward, v.up)), up = cross(right, forward);
    auto world = [&](Vec3 a) { return right * a.x + up * a.y - forward * a.z; };
    for (int i = 0; i < 2; i++)
    {
        seen[i] = v;
        seen[i].eye = v.eye + world(eyes[i].pose.at) * scale;
        seen[i].center = seen[i].eye + world(eyes[i].pose.turn({ 0, 0, -1 }));
        seen[i].up = world(eyes[i].pose.turn({ 0, 1, 0 }));
        std::copy(eyes[i].edges, eyes[i].edges + 4, seen[i].edges);
    }
    between = seen[0];
    between.eye = (seen[0].eye + seen[1].eye) * 0.5f;
    // Nobody can walk into the Earth.
    const float height = length(between.eye), lowest = 1 + 0.2f * scale * Near;
    if (height < lowest)
    {
        const Vec3 out = between.eye * (lowest / std::max(height, 0.01f) - 1);
        for (View* a : { &seen[0], &seen[1], &between }) { a->eye = a->eye + out; a->center = a->center + out; }
    }
    between.center = between.eye + (seen[0].center - seen[0].eye);

    // Each eye sees round Earth's edge a little differently, so at sunrise only one would see the sun, which is hard to look
    // at. Near the edge the sun is therefore drawn as high above it for each eye as it is from between them.
    auto above = [&](Vec3 eye, Vec3 sun) { return std::acos(std::clamp(dot(normalize(eye) * -1, sun), -1.0f, 1.0f)) - std::asin(1 / length(eye)); };
    const float angle = above(between.eye, v.sun);
    float share = std::clamp(1.5f - std::fabs(angle) * 180 / Pi / 20, 0.0f, 1.0f);   // all of it within 10 degrees, none beyond 30
    share *= share * (3 - 2 * share);
    for (View& a : seen)
    {
        const Vec3 earth = normalize(a.eye) * -1, side = v.sun - earth * dot(v.sun, earth);
        if (length(side) < 1e-3f) continue;
        const float real = above(a.eye, v.sun), t = real + (angle - real) * share + std::asin(1 / length(a.eye));
        a.disc = earth * std::cos(t) + normalize(side) * std::sin(t);
    }
}

// Pictures or timings of what both eyes see, without a headset: they look straight ahead, about as wide as a Quest 3 shows.
void test(Gpu& gpu, Scene& scene, State& state, int w, int h, bool measure, const std::string& picture)
{
    const SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;   // as in a headset
    scene.init(format);
    SDL_GPUTexture* targets[2];
    for (auto& t : targets) { t = gpu.createTexture(w, h, format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET); gpu.textures.push_back(t); }
    Eye eyes[2];
    for (int i = 0; i < 2; i++)
    {
        eyes[i].pose.at.x = i ? 0.032f : -0.032f;
        const float edges[4] = { i ? -0.84f : -1.38f, i ? 1.38f : 0.84f, -1.43f, 0.97f };
        std::copy(edges, edges + 4, eyes[i].edges);
    }
    View seen[2], between;
    auto look = [&] { place(state.view(), eyes, seen, between); };
    if (!measure)
    {
        look();
        scene.setLook(state.look());
        scene.settle(between, w, h);
        SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        scene.drawEyes(cmd, between, seen, w, h, targets, 0);
        saveScreenshot(gpu, cmd, targets[0], picture, w, h);
        cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
        saveScreenshot(gpu, cmd, targets[1], picture + "_right.png", w, h);
        SDL_Log("saved both eyes, exposure %.3f", scene.exposure.value);
        return;
    }
    for (const char* name : { "0", "1", "2b", "7a" })
    {
        int shot = 0;
        while (State::shotName(shot) != name) shot++;
        state.play(State::Show, shot);
        state.time = 6;
        scene.setLook(state.look());
        look();
        scene.settle(between, w, h);
        auto frames = [&](int count)
        {
            std::vector<SDL_GPUFence*> fences;
            const Uint64 start = SDL_GetTicksNS();
            for (int i = 0; i < count; i++)
            {
                state.advance(1 / 72.0f);
                look();
                SDL_GPUCommandBuffer* cmd = check(SDL_AcquireGPUCommandBuffer(gpu.device));
                stopwatch.last = SDL_GetTicksNS();
                scene.drawEyes(cmd, between, seen, w, h, targets, 1 / 72.0f);
                scene.exposure.submit(cmd);
                SDL_GPUCommandBuffer* end = check(SDL_AcquireGPUCommandBuffer(gpu.device));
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
        text << std::fixed << "both eyes at " << w << "x" << h << ", shot " << name << ": " << frames(60) << " ms, scattering tables " << scene.atmosphereTime / 60e6 << "; one step at a time:";
        stopwatch = {};
        stopwatch.on = true;
        frames(20);
        for (const auto& s : stopwatch.steps) text << " " << s.first << " " << s.second / 20e6 << ",";
        stopwatch = {};
        SDL_Log("%s", text.str().c_str());
    }
}
}
