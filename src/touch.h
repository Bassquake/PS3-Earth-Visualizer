// Text and buttons over the picture, and touch control, for phones and headsets. Included by main.cpp after Pipeline.

#pragma once

// Drawn by SDL's software renderer into a small picture, which is only sent to the GPU when it changes.
struct Overlay
{
    struct Button { int id; std::string label; SDL_FRect box; bool on = false; };   // on: the one of its row that is in use
    struct Row { std::string label; std::vector<Button> buttons; };                 // their boxes are worked out by setRows
    struct Label { std::string text; float x, y; };

    Gpu& gpu;
    Pipeline pipeline;
    SDL_GPUSampler* sampler = nullptr;
    SDL_Surface* surface = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTransferBuffer* transfer = nullptr;
    int width = 0, height = 0;           // in units of its own; letters are 8 wide and high
    std::string drawn;                   // what the picture shows now
    std::vector<Button> buttons;
    std::vector<Label> labels;           // in front of rows of buttons
    float top = 14;                      // where lines start
    float near = 12;                     // how far below a button still counts as on it, and half of that above
    std::vector<std::string> lines;      // from the top; one that starts with ! is a warning
    SDL_FPoint cursor{ -1, -1 };         // from 0 to 1, for a pointer that has no other mark
    SDL_FColor backdrop{ 0.01f, 0.015f, 0.03f, 1 };   // when nothing is behind it, with premultiplied alpha
    bool linear = false;                 // the target turns light into sRGB itself
    std::function<void(SDL_Renderer*)> paint;   // draws something more, which painted describes
    std::string painted;

    Overlay(Gpu& g, SDL_GPUTextureFormat format) : gpu(g)
    {
        PipelineOptions o{ format };
        o.vertexShader = "shaders/tone";
        o.over = true;
        pipeline.init(gpu, "shaders/ui", o);
        sampler = gpu.createSampler(SDL_GPU_FILTER_NEAREST, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE);
    }
    ~Overlay() { release(); }
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    void release()
    {
        SDL_DestroyRenderer(renderer);
        SDL_DestroySurface(surface);
        SDL_ReleaseGPUTexture(gpu.device, texture);
        SDL_ReleaseGPUTransferBuffer(gpu.device, transfer);
        renderer = nullptr; surface = nullptr; texture = nullptr; transfer = nullptr;
    }

    // Call this first when the size of the screen may have changed.
    void resize(int w, int h, int leastWide = 400, int leastHigh = 270)
    {
        // At least 400 wide, so that the buttons also fit in a narrow window.
        const int high = std::max(leastHigh, int(std::ceil(float(leastWide) * h / std::max(1, w)))), wide = w * high / std::max(1, h);
        if (wide == width && high == height) return;
        release();
        width = wide; height = high;
        surface = check(SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32));
        renderer = check(SDL_CreateSoftwareRenderer(surface));
        texture = gpu.createTexture(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        transfer = gpu.createTransfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, width * height * 4);
        drawn = "?";
    }

    // A row of buttons along the bottom, in the middle. lit: the id of one that is on.
    void setButtons(const std::vector<std::pair<int, std::string>>& wanted, int lit = -1)
    {
        const float gap = 6, high = 32;
        float whole = -gap;
        for (const auto& b : wanted) whole += b.second.size() * 8 + 16 + gap;
        float x = std::floor((width - whole) / 2);
        buttons.clear();
        labels.clear();
        near = 12;
        for (const auto& b : wanted)
        {
            const float wide = b.second.size() * 8.0f + 16;
            buttons.push_back({ b.first, b.second, { x, height - high - 12, wide, high }, b.first == lit });
            x += wide + gap;
        }
    }

    // Rows of buttons above each other, each with a label in front of it.
    void setRows(const std::vector<Row>& rows)
    {
        buttons.clear();
        labels.clear();
        near = 5;
        float y = 0;
        for (const Row& r : rows)
        {
            float x = 170;
            labels.push_back({ r.label, 24, y + 12 });
            for (Button b : r.buttons)
            {
                b.box = { x, y, b.label.size() * 8.0f + 16, 32 };
                if (x + b.box.w > width - 12) { x = b.box.x = 170; y = b.box.y = y + 42; }   // those that do not fit go below
                x += b.box.w + 6;
                buttons.push_back(b);
            }
            y += 42;
        }
        const float down = height - 2 - y;   // the last row is as low as setButtons puts it
        for (Button& b : buttons) b.box.y += down;
        for (Label& l : labels) l.y += down;
    }

    // The button at a place on the screen, given from 0 to 1, or -1.
    int at(float x, float y) const
    {
        const SDL_FPoint p{ x * width, y * height };
        for (const Button& b : buttons)
        {
            const SDL_FRect area{ b.box.x - 3, b.box.y - near / 2, b.box.w + 6, b.box.h + near * 1.5f };
            if (SDL_PointInRectFloat(&p, &area)) return b.id;
        }
        return -1;
    }

    // Outside a render pass. target already has a picture, unless clear is set.
    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, int pressed, bool clear)
    {
        const int px = int(cursor.x * width), py = int(cursor.y * height);
        std::string now = std::to_string(pressed) + (cursor.x < 0 ? "" : " " + std::to_string(px) + " " + std::to_string(py));
        for (const Button& b : buttons) now += (b.on ? "|*" : "|") + b.label;
        for (const Label& l : labels) now += "|" + l.text;
        for (const std::string& l : lines) now += "\n" + l;
        now += painted;
        if (now != drawn)
        {
            drawn = now;
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
            SDL_RenderClear(renderer);
            for (const Button& b : buttons)
            {
                if (b.id == pressed || b.on) SDL_SetRenderDrawColor(renderer, 40, 90, 170, 230);
                else SDL_SetRenderDrawColor(renderer, 24, 34, 58, 170);
                SDL_RenderFillRect(renderer, &b.box);
                SDL_SetRenderDrawColor(renderer, 220, 230, 245, 255);
                SDL_RenderDebugText(renderer, b.box.x + 8, b.box.y + 12, b.label.c_str());
            }
            for (const Label& l : labels) SDL_RenderDebugText(renderer, l.x, l.y, l.text.c_str());   // in the colour of the last button
            float y = top;
            for (const std::string& l : lines)
            {
                const bool warning = !l.empty() && l[0] == '!';
                const char* text = l.c_str() + warning;
                if (warning) SDL_SetRenderDrawColor(renderer, 255, 200, 90, 255);
                else SDL_SetRenderDrawColor(renderer, 220, 230, 245, 255);
                SDL_RenderDebugText(renderer, std::floor((width - SDL_strlen(text) * 8.0f) / 2), y, text);
                y += 14;
            }
            if (paint) paint(renderer);
            if (cursor.x >= 0)
            {
                const SDL_FRect edge{ px - 3.0f, py - 3.0f, 7, 7 }, dot{ px - 2.0f, py - 2.0f, 5, 5 };
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderFillRect(renderer, &edge);
                SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
                SDL_RenderFillRect(renderer, &dot);
            }
            SDL_RenderPresent(renderer);
            std::vector<Uint8> pixels(width * height * 4);
            for (int row = 0; row < height; row++)
                std::memcpy(&pixels[row * width * 4], static_cast<const Uint8*>(surface->pixels) + row * surface->pitch, width * 4);
            if (linear)
                for (size_t i = 0; i < pixels.size(); i++)
                    if (i % 4 != 3) pixels[i] = Uint8(std::pow(pixels[i] / 255.0f, 2.2f) * 255 + 0.5f);
            gpu.fill(transfer, pixels.data(), Uint32(pixels.size()));
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            gpu.copyToTexture(copy, transfer, texture, width, height);
            SDL_EndGPUCopyPass(copy);
        }
        SDL_GPUColorTargetInfo colour{};
        colour.texture = target;
        colour.clear_color = backdrop;
        colour.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        colour.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colour, 1, nullptr);
        pipeline.set("picture", texture, sampler);
        pipeline.apply(cmd, pass);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
};

// Turns fingers, or the mouse, into taps on buttons, dragging and pinching. A headset's pointer is a finger too.
struct Touch
{
    struct Finger { SDL_FingerID id; float x, y; };
    std::vector<Finger> fingers;
    float moved = 0;                 // how far the first finger has gone, in parts of the screen's height
    bool pinched = false;
    int pressed = -1;                // the button under the first finger

    int tapped = -1;                 // results for this frame: a button,
    bool tappedPicture = false;      // or somewhere else,
    float dragX = 0, dragY = 0;      // or a movement in parts of the screen's height,
    float zoom = 1;                  // or a change of distance

    void begin() { tapped = -1; tappedPicture = false; dragX = dragY = 0; zoom = 1; }
    void cancel() { fingers.clear(); pressed = -1; }

    void handle(SDL_Event e, SDL_Window* window, const Overlay& overlay)
    {
        int w = 1, h = 1;
        SDL_GetWindowSize(window, &w, &h);
        const float aspect = float(w) / std::max(1, h);
        const SDL_FingerID mouse = SDL_FingerID(-1);
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) down(mouse, e.button.x / w, e.button.y / h, overlay);
        else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) up(mouse, overlay);
        else if (e.type == SDL_EVENT_MOUSE_MOTION) move(mouse, e.motion.x / w, e.motion.y / h, aspect);
        else if (e.type == SDL_EVENT_MOUSE_WHEEL) zoom *= std::pow(0.9f, e.wheel.y);
        else if (e.type == SDL_EVENT_FINGER_DOWN) down(e.tfinger.fingerID, e.tfinger.x, e.tfinger.y, overlay);
        else if (e.type == SDL_EVENT_FINGER_UP) up(e.tfinger.fingerID, overlay);
        else if (e.type == SDL_EVENT_FINGER_CANCELED) cancel();
        else if (e.type == SDL_EVENT_FINGER_MOTION) move(e.tfinger.fingerID, e.tfinger.x, e.tfinger.y, aspect);
    }

private:
    void down(SDL_FingerID id, float x, float y, const Overlay& overlay)
    {
        if (fingers.empty()) { moved = 0; pinched = false; pressed = overlay.at(x, y); }
        else { pinched = true; pressed = -1; }
        fingers.push_back({ id, x, y });
    }
    void up(SDL_FingerID id, const Overlay& overlay)
    {
        for (size_t i = 0; i < fingers.size(); i++)
        {
            if (fingers[i].id != id) continue;
            const Finger f = fingers[i];
            fingers.erase(fingers.begin() + i);
            if (!fingers.empty()) return;
            if (pressed >= 0) { if (overlay.at(f.x, f.y) == pressed) tapped = pressed; }
            else if (!pinched && moved < 0.03f) tappedPicture = true;
            pressed = -1;
            return;
        }
    }
    void move(SDL_FingerID id, float x, float y, float aspect)
    {
        for (Finger& f : fingers)
        {
            if (f.id != id) continue;
            const float before = spread(aspect), dx = (x - f.x) * aspect, dy = y - f.y;
            f.x = x; f.y = y;
            if (fingers.size() == 1 && pressed < 0 && !pinched)
            {
                moved += std::sqrt(dx * dx + dy * dy);
                if (moved >= 0.03f) { dragX += dx; dragY += dy; }
            }
            else if (fingers.size() == 2)
            {
                const float after = spread(aspect);
                if (before > 0.02f && after > 0.02f) zoom *= before / after;
            }
            return;
        }
    }
    float spread(float aspect) const
    {
        if (fingers.size() < 2) return 0;
        const float dx = (fingers[0].x - fingers[1].x) * aspect, dy = fingers[0].y - fingers[1].y;
        return std::sqrt(dx * dx + dy * dy);
    }
};
