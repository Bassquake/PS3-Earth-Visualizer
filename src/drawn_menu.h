// The menu where the system has none to offer, such as on Linux. Included by main.cpp after Overlay.

#pragma once

#include "menu.h"

struct DrawnMenu
{
    Overlay& overlay;
    std::vector<MenuItem> items;
    bool open = false;
    float x = 0, y = 0;        // where it was asked for, from 0 to 1
    int hover = -1;
    SDL_FRect box{};           // in the overlay's units

    static constexpr float Row = 20, Line = 9, Edge = 4;

    explicit DrawnMenu(Overlay& o) : overlay(o) {}

    void show(const std::vector<MenuItem>& wanted, float atX, float atY)
    {
        items = wanted;
        x = atX; y = atY;
        hover = -1;
        box = {};
        open = true;
    }

    // The item at a place in the window, from 0 to 1, or -1.
    int at(float px, float py) const
    {
        const SDL_FPoint p{ px * overlay.width, py * overlay.height };
        if (!SDL_PointInRectFloat(&p, &box)) return -1;
        float top = box.y + Edge;
        for (size_t i = 0; i < items.size(); i++)
        {
            const float high = items[i].id ? Row : Line;
            if (p.y >= top && p.y < top + high) return items[i].id && items[i].enabled ? int(i) : -1;
            top += high;
        }
        return -1;
    }

    // Returns the id of what was chosen, or 0. used: the event was for the menu and for nothing else.
    int handle(const SDL_Event& e, SDL_Window* window, bool& used)
    {
        int w = 1, h = 1;
        SDL_GetWindowSize(window, &w, &h);
        const float px = e.button.x / std::max(1, w), py = e.button.y / std::max(1, h);
        used = true;
        if (e.type == SDL_EVENT_MOUSE_MOTION) hover = at(e.motion.x / std::max(1, w), e.motion.y / std::max(1, h));
        else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        {
            const SDL_FPoint p{ px * overlay.width, py * overlay.height };
            if (!SDL_PointInRectFloat(&p, &box)) open = false;
        }
        else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP)
        {
            const int i = at(px, py);
            if (i >= 0) { open = false; return items[i].id; }
        }
        else if (e.type == SDL_EVENT_KEY_DOWN)
        {
            if (e.key.key == SDLK_UP || e.key.key == SDLK_DOWN)
            {
                const int count = int(items.size()), step = e.key.key == SDLK_DOWN ? 1 : count - 1;
                int i = hover < 0 ? (step == 1 ? count - 1 : 0) : hover;
                for (int n = 0; n < count; n++) { i = (i + step) % count; if (items[i].id && items[i].enabled) { hover = i; break; } }
            }
            else if ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && hover >= 0) { open = false; return items[hover].id; }
            else { open = false; used = e.key.key == SDLK_ESCAPE; }   // other keys do what they always do
        }
        else used = e.type == SDL_EVENT_MOUSE_WHEEL;
        return 0;
    }

    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, int w, int h)
    {
        size_t text = 0, key = 0;
        float high = 2 * Edge;
        for (const MenuItem& i : items) { text = std::max(text, i.text.size()); key = std::max(key, i.key.size()); high += i.id ? Row : Line; }
        const float wide = 28 + text * 8.0f + 24 + key * 8.0f + 12;
        int scale = std::max(2, int(h / 540.0f + 0.5f));   // letters are 8 pixels high times this
        while (scale > 1 && (h / scale < high || w / scale < wide)) scale--;
        overlay.resize(w, h, 1, std::max(1, h / scale));
        box = { std::floor(std::clamp(x * overlay.width, 0.0f, std::max(0.0f, overlay.width - wide))),
                std::floor(std::clamp(y * overlay.height, 0.0f, std::max(0.0f, overlay.height - high))), wide, high };
        overlay.buttons.clear(); overlay.labels.clear(); overlay.lines.clear();
        overlay.painted = std::to_string(box.x) + " " + std::to_string(box.y) + " " + std::to_string(hover);
        for (const MenuItem& i : items) overlay.painted += i.text + (i.on ? "*" : "") + (i.enabled ? "" : "-");
        overlay.paint = [this](SDL_Renderer* r) { paint(r); };
        overlay.draw(cmd, target, -1, false);
    }

private:
    void paint(SDL_Renderer* r) const
    {
        SDL_SetRenderDrawColor(r, 160, 160, 160, 255);
        SDL_RenderFillRect(r, &box);
        const SDL_FRect inside{ box.x + 1, box.y + 1, box.w - 2, box.h - 2 };
        SDL_SetRenderDrawColor(r, 43, 43, 43, 255);
        SDL_RenderFillRect(r, &inside);
        float top = box.y + Edge;
        for (size_t n = 0; n < items.size(); n++)
        {
            const MenuItem& i = items[n];
            if (!i.id)
            {
                SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
                SDL_RenderLine(r, box.x + 28, top + 4, box.x + box.w - 5, top + 4);
                top += Line;
                continue;
            }
            if (int(n) == hover)
            {
                const SDL_FRect bar{ box.x + 3, top, box.w - 6, Row };
                SDL_SetRenderDrawColor(r, 75, 75, 75, 255);
                SDL_RenderFillRect(r, &bar);
            }
            const Uint8 light = i.enabled ? 255 : 115;
            SDL_SetRenderDrawColor(r, light, light, light, 255);
            if (i.on)
                for (float d : { 0.0f, 1.0f })
                {
                    SDL_RenderLine(r, box.x + 10, top + 9 + d, box.x + 13, top + 12 + d);
                    SDL_RenderLine(r, box.x + 13, top + 12 + d, box.x + 19, top + 6 + d);
                }
            SDL_RenderDebugText(r, box.x + 28, top + 6, i.text.c_str());
            SDL_RenderDebugText(r, box.x + box.w - 12 - i.key.size() * 8.0f, top + 6, i.key.c_str());
            top += Row;
        }
    }
};