// See track.h. Places, sizes and colours were measured in a picture of a PS3 at 1920x1080. All numbers below are in its pixels.

#include "track.h"

#include <windows.h>

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#pragma comment(lib, "d2d1")
#pragma comment(lib, "dwrite")
#pragma comment(lib, "windowscodecs")

using Microsoft::WRL::ComPtr;

namespace
{
constexpr float Width = 1920, Height = 1080, Top = 800;   // the strip starts at Top

void check(HRESULT result, const char* what)
{
    if (FAILED(result)) throw std::runtime_error(std::string("The track cannot be shown: ") + what);
}

std::wstring wide(const std::string& s)
{
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}

std::wstring clock(double seconds)
{
    const long long s = std::max(0LL, (long long)(seconds));
    wchar_t text[40];
    std::swprintf(text, 40, L"%02lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    return text;
}

D2D1_COLOR_F grey(float r, float g, float b, float a = 1) { return D2D1::ColorF(r / 255, g / 255, b / 255, a); }
}

struct TrackPicture::Parts
{
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory5> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFontCollection1> fonts;   // the one from the file, if it is there
    std::wstring family = L"Segoe UI";

    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;       // draws in bitmap
    ComPtr<ID2D1Bitmap> cover;
    std::shared_ptr<const std::vector<std::uint8_t>> coverFile;
    float coverSize = 0;
    std::wstring drawn;                     // what the picture shows now

    float scale = 1;
    int w = 0;

    // ---- from the PS3's pixels to those of the strip ----

    float left(float x) const { return x * scale; }
    float right(float x) const { return w - (Width - x) * scale; }   // for what keeps its distance to the right edge
    float down(float y) const { return (y - Top) * scale; }

    ComPtr<ID2D1SolidColorBrush> solid(D2D1_COLOR_F colour)
    {
        ComPtr<ID2D1SolidColorBrush> b;
        check(target->CreateSolidColorBrush(colour, &b), "no brush");
        return b;
    }

    struct Stop { float at; D2D1_COLOR_F colour; };
    ComPtr<ID2D1LinearGradientBrush> gradient(float from, float to, std::initializer_list<Stop> stops)
    {
        std::vector<D2D1_GRADIENT_STOP> list;
        for (const Stop& s : stops) list.push_back({ s.at, s.colour });
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1LinearGradientBrush> b;
        check(target->CreateGradientStopCollection(list.data(), UINT32(list.size()), &collection), "no colours");
        check(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ 0, from }, { 0, to }), collection.Get(), &b), "no brush");
        return b;
    }

    // ---- shapes ----

    void polygon(std::initializer_list<D2D1_POINT_2F> points, ID2D1Brush* brush)
    {
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        check(d2d->CreatePathGeometry(&path), "no shape");
        check(path->Open(&sink), "no shape");
        sink->BeginFigure({ left(points.begin()->x), down(points.begin()->y) }, D2D1_FIGURE_BEGIN_FILLED);
        for (const D2D1_POINT_2F& p : points) sink->AddLine({ left(p.x), down(p.y) });
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close(), "no shape");
        target->FillGeometry(path.Get(), brush);
    }

    // Heavy letters stretched into a box, as on the badges. Returns nothing for text without letters.
    ComPtr<ID2D1TransformedGeometry> letters(const std::wstring& text, DWRITE_FONT_WEIGHT weight, D2D1_RECT_F box, bool keepShape)
    {
        ComPtr<IDWriteFontCollection> system;
        ComPtr<IDWriteFontFamily> arial;
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFontFace> face;
        UINT32 index = 0;
        BOOL found = FALSE;
        check(dwrite->GetSystemFontCollection(&system), "no fonts");
        check(system->FindFamilyName(L"Arial", &index, &found), "no fonts");
        check(system->GetFontFamily(found ? index : 0, &arial), "no fonts");
        check(arial->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font), "no fonts");
        check(font->CreateFontFace(&face), "no fonts");
        std::vector<UINT32> codes(text.begin(), text.end());
        std::vector<UINT16> glyphs(codes.size());
        check(face->GetGlyphIndices(codes.data(), UINT32(codes.size()), glyphs.data()), "no letters");
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        check(d2d->CreatePathGeometry(&path), "no shape");
        check(path->Open(&sink), "no shape");
        check(face->GetGlyphRunOutline(100, glyphs.data(), nullptr, nullptr, UINT32(glyphs.size()), FALSE, FALSE, sink.Get()), "no letters");
        check(sink->Close(), "no shape");
        D2D1_RECT_F is;
        check(path->GetBounds(nullptr, &is), "no shape");
        ComPtr<ID2D1TransformedGeometry> result;
        if (!(is.right > is.left) || !(is.bottom > is.top)) return result;
        const float high = (box.bottom - box.top) / (is.bottom - is.top);
        float across = (box.right - box.left) / (is.right - is.left);
        if (keepShape) across = std::min(across, high * 1.18f);   // only as wide as the PS3's MP3
        const float middle = (box.left + box.right) / 2 - across * (is.left + is.right) / 2;
        check(d2d->CreateTransformedGeometry(path.Get(), { across, 0, 0, high, middle, box.top - high * is.top }, &result), "no shape");
        return result;
    }

    ComPtr<IDWriteTextLayout> layout(const std::wstring& text, float size, float room)
    {
        ComPtr<IDWriteTextFormat> format;
        ComPtr<IDWriteTextLayout> result;
        check(dwrite->CreateTextFormat(family.c_str(), fonts.Get(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                       size * scale, L"", &format), "no font");
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteInlineObject> dots;
        const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(format.Get(), &dots))) format->SetTrimming(&trimming, dots.Get());
        check(dwrite->CreateTextLayout(text.c_str(), UINT32(text.size()), format.Get(), std::max(1.0f, room), 1000, &result), "no text");
        return result;
    }

    // Letters stand on baseline. x is their left end, or their right end if room is 0.
    void write(const std::wstring& text, float size, float x, float baseline, float room, ID2D1Brush* brush)
    {
        if (text.empty()) return;
        ComPtr<IDWriteTextLayout> l = layout(text, size, room > 0 ? room : 100000);
        if (room <= 0)
        {
            DWRITE_TEXT_METRICS m;
            check(l->GetMetrics(&m), "no text");
            x -= m.width;
        }
        std::vector<DWRITE_LINE_METRICS> lines(1);
        UINT32 count = 0;
        HRESULT result = l->GetLineMetrics(lines.data(), 1, &count);
        if (result == E_NOT_SUFFICIENT_BUFFER) { lines.resize(count); result = l->GetLineMetrics(lines.data(), count, &count); }
        check(result, "no text");
        target->DrawTextLayout({ x, down(baseline) - lines[0].baseline }, l.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    // ---- the parts of the display ----

    void icons(const Track& t)
    {
        const auto metal = gradient(down(833), down(862), { { 0, grey(242, 242, 242) }, { 0.2f, grey(226, 226, 226) }, { 1, grey(210, 210, 210) } });
        if (t.paused)
        {
            target->FillRectangle({ left(151.3f), down(832.7f), left(161.4f), down(861.8f) }, metal.Get());
            target->FillRectangle({ left(166.8f), down(832.7f), left(176.9f), down(861.8f) }, metal.Get());
        }
        else polygon({ { 152, 832.7f }, { 178, 847.2f }, { 152, 861.8f } }, metal.Get());

        if (t.repeat != Track::NoRepeat)
        {
            target->DrawRoundedRectangle({ { left(245.7f), down(837.2f), left(310.3f), down(854.8f) }, 8.8f * scale, 8.8f * scale }, metal.Get(), 2.5f * scale);
            polygon({ { 259.2f, 832.7f }, { 281, 837.8f }, { 259.2f, 843 } }, metal.Get());
            polygon({ { 296.8f, 848.8f }, { 275, 854 }, { 296.8f, 859.3f } }, metal.Get());
        }
        if (t.repeat == Track::RepeatOne)
            polygon({ { 332.4f, 835 }, { 336.2f, 835 }, { 336.2f, 855.8f }, { 331.7f, 855.8f }, { 331.7f, 842 }, { 327, 842 }, { 327, 839.4f }, { 330.6f, 838.2f } }, metal.Get());
        if (t.shuffle)
        {
            const float to = t.repeat == Track::NoRepeat ? 245 - 360.0f : t.repeat == Track::RepeatAll ? 327 - 360.0f : 0;   // moves up
            target->FillRoundedRectangle({ { left(360.2f + to), down(836), left(435 + to), down(856) }, 10 * scale, 10 * scale }, metal.Get());
            if (auto shape = letters(L"SHUF", DWRITE_FONT_WEIGHT_BOLD, { left(366.9f + to), down(838.8f), left(428.6f + to), down(853) }, false))
                target->FillGeometry(shape.Get(), solid(grey(8, 8, 8)).Get());
        }
    }

    void readCover(const Track& t)
    {
        const float size = std::max(1.0f, std::round(100 * scale));
        if (coverFile == t.cover && coverSize == size) return;
        cover.Reset();
        coverFile = t.cover;
        coverSize = size;
        if (!t.cover || t.cover->empty()) return;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        UINT cw = 0, ch = 0;
        if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(t.cover->data()), DWORD(t.cover->size()))) ||
            FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)) ||
            FAILED(frame->GetSize(&cw, &ch)) || cw == 0 || ch == 0) return;   // a kind of picture that Windows cannot read
        const float fit = size / std::max(cw, ch);
        if (FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
            FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(converter.Get(), std::max(1u, UINT(cw * fit + 0.5f)), std::max(1u, UINT(ch * fit + 0.5f)), WICBitmapInterpolationModeFant))) return;
        target->CreateBitmapFromWicBitmap(scaler.Get(), nullptr, &cover);
    }

    void drawCover()
    {
        const float x = std::round(left(118)), y = std::round(down(893));
        if (cover)
        {
            const D2D1_SIZE_F s = cover->GetSize();
            const float cx = std::floor(x + (coverSize - s.width) / 2), cy = std::floor(y + (coverSize - s.height) / 2);
            target->DrawBitmap(cover.Get(), D2D1::RectF(cx, cy, cx + s.width, cy + s.height));
            return;
        }
        // Not Sony's picture for music without a cover, just a plain note.
        target->FillRectangle({ x, y, x + coverSize, y + coverSize }, gradient(y, y + coverSize, { { 0, grey(38, 42, 56) }, { 1, grey(84, 88, 104) } }).Get());
        const auto light = solid(grey(205, 208, 216));
        target->FillEllipse({ { left(155), down(964) }, 10 * scale, 7.5f * scale }, light.Get());
        target->FillEllipse({ { left(185), down(957) }, 10 * scale, 7.5f * scale }, light.Get());
        polygon({ { 160.5f, 922 }, { 195, 914 }, { 195, 957 }, { 190.5f, 957 }, { 190.5f, 927 }, { 165, 933 }, { 165, 964 }, { 160.5f, 964 } }, light.Get());
    }

    void badge(const std::string& format)
    {
        const float x = right(1703.5f), end = right(1789.2f);
        target->FillRoundedRectangle({ { x, down(914.3f), end, down(935.8f) }, 2.5f * scale, 2.5f * scale },
            gradient(down(914.3f), down(935.8f), { { 0, grey(140, 140, 140) }, { 0.1f, grey(116, 118, 120) }, { 0.3f, grey(70, 74, 79) }, { 0.42f, grey(69, 73, 78) },
                { 0.7f, grey(95, 97, 99) }, { 0.86f, grey(122, 122, 122) }, { 0.92f, grey(146, 146, 146) }, { 1, grey(134, 134, 134) } }).Get());
        const D2D1_RECT_F box{ x + 7 * scale, down(918), end - 7 * scale, down(932) };
        if (auto shape = letters(wide(format), DWRITE_FONT_WEIGHT_BLACK, box, true))
        {
            target->SetTransform(D2D1::Matrix3x2F::Translation(1.2f * scale, 1.4f * scale));
            target->FillGeometry(shape.Get(), solid(grey(20, 20, 22, 0.75f)).Get());
            target->SetTransform(D2D1::Matrix3x2F::Identity());
            target->FillGeometry(shape.Get(), gradient(box.top, box.bottom, { { 0, grey(200, 200, 204) }, { 0.35f, grey(240, 240, 242) }, { 1, grey(183, 183, 183) } }).Get());
        }
        const auto wave = solid(grey(100, 100, 103));
        const auto arc = [&](float at, float bulge, float half, float thick)
        {
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            check(d2d->CreatePathGeometry(&path), "no shape");
            check(path->Open(&sink), "no shape");
            sink->BeginFigure({ right(at), down(925 - half) }, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddQuadraticBezier({ { right(at + bulge * 2), down(925) }, { right(at), down(925 + half) } });
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            check(sink->Close(), "no shape");
            target->DrawGeometry(path.Get(), wave.Get(), thick * scale);
        };
        arc(1793.3f, 2, 5, 2.4f);
        arc(1798.2f, 3.6f, 10, 2.6f);
    }

    void details(const Track& t, double position, float done)
    {
        const auto white = solid(grey(255, 255, 255));
        if (t.number) write(std::to_wstring(t.number) + L"/" + std::to_wstring(t.count), 24, right(1804), 854.8f, 0, white.Get());
        write(clock(position) + (t.length > 0 ? L" / " + clock(t.length + 0.5) : L""), 24, right(1416), 933.8f, 285 * scale, white.Get());
        if (!t.format.empty()) badge(t.format);

        const float x = right(1417.8f), end = right(1804.2f);
        const D2D1_ROUNDED_RECT bar{ { x, down(963.4f), end, down(975.2f) }, 5.5f * scale, 5.5f * scale };
        target->FillRoundedRectangle(bar, gradient(down(963.4f), down(975.2f), { { 0, grey(110, 110, 108) }, { 0.12f, grey(112, 112, 110) }, { 0.22f, grey(78, 78, 76) }, { 0.32f, grey(69, 69, 67) },
            { 0.7f, grey(94, 92, 91) }, { 0.86f, grey(124, 122, 120) }, { 1, grey(120, 118, 116) } }).Get());
        target->DrawRoundedRectangle({ { x + 0.75f * scale, down(964.1f), end - 0.75f * scale, down(974.5f) }, 5 * scale, 5 * scale }, solid(grey(118, 117, 115)).Get(), 1.5f * scale);
        if (done > 0)
            target->FillRectangle({ right(1421), down(965.5f), right(1421 + 380 * done), down(973) },
                gradient(down(965.5f), down(973), { { 0, grey(200, 236, 110) }, { 0.15f, grey(214, 249, 117) }, { 0.28f, grey(170, 215, 52) }, { 0.52f, grey(118, 154, 30) },
                    { 0.68f, grey(115, 148, 28) }, { 0.9f, grey(176, 200, 112) }, { 1, grey(176, 200, 112) } }).Get());
    }
};

TrackPicture::TrackPicture(const std::string& font) : parts(std::make_unique<Parts>())
{
    Parts& p = *parts;
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&p.d2d)), "no Direct2D");
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(p.dwrite.GetAddressOf())), "no DirectWrite");
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&p.wic)), "no imaging");

    ComPtr<IDWriteFontFile> file;
    ComPtr<IDWriteFontSetBuilder1> builder;
    ComPtr<IDWriteFontSet> set;
    ComPtr<IDWriteFontCollection1> fonts;
    ComPtr<IDWriteFontFamily1> first;
    ComPtr<IDWriteLocalizedStrings> names;
    wchar_t name[200];
    if (GetFileAttributesW(wide(font).c_str()) != INVALID_FILE_ATTRIBUTES &&
        SUCCEEDED(p.dwrite->CreateFontFileReference(wide(font).c_str(), nullptr, &file)) && SUCCEEDED(p.dwrite->CreateFontSetBuilder(&builder)) &&
        SUCCEEDED(builder->AddFontFile(file.Get())) && SUCCEEDED(builder->CreateFontSet(&set)) &&
        SUCCEEDED(p.dwrite->CreateFontCollectionFromFontSet(set.Get(), &fonts)) && fonts->GetFontFamilyCount() > 0 &&
        SUCCEEDED(fonts->GetFontFamily(0, &first)) && SUCCEEDED(first->GetFamilyNames(&names)) && SUCCEEDED(names->GetString(0, name, 200)))
    {
        p.fonts = fonts;
        p.family = name;
    }
}
TrackPicture::~TrackPicture() = default;

bool TrackPicture::draw(const Track& t, Hide hide, int w, int h)
{
    Parts& p = *parts;
    if (!t.playing || hide == Hide::Both || w < 32 || h < 32)
    {
        const bool changed = height != 0;
        width = height = 0;
        p.drawn.clear();
        return changed;
    }
    // In small panels the letters stay large enough to read.
    p.scale = std::max(std::min(w / Width, h / Height), 0.42f);
    p.w = w;
    const bool rightSide = w >= 900 * p.scale && hide != Hide::Right;
    const int high = std::min(h, int(std::ceil((Height - Top) * p.scale)));

    const double position = t.length > 0 ? std::clamp(t.position, 0.0, t.length) : std::max(0.0, t.position);
    const float done = t.length > 0 ? float(position / t.length) : 0;
    std::wstring now = std::to_wstring(w) + L"x" + std::to_wstring(h) + L" " + std::to_wstring(int(hide)) + L" " + std::to_wstring((long long)position) + L" " +
        std::to_wstring(int(done * 380 * p.scale + 0.5f)) + L" " + std::to_wstring(t.length) + L" " + std::to_wstring(t.paused) + std::to_wstring(t.shuffle) + std::to_wstring(int(t.repeat)) +
        L" " + std::to_wstring(t.number) + L"/" + std::to_wstring(t.count) + L" " + wide(t.title) + L"\n" + wide(t.details) + L"\n" + wide(t.format);
    if (now == p.drawn && p.coverFile == t.cover) return false;
    p.drawn = now;

    // The strip is cut off at the top in very low panels, so everything is moved up by the difference.
    const int whole = int(std::ceil((Height - Top) * p.scale));
    if (width != w || height != high || !p.target)
    {
        p.target.Reset(); p.bitmap.Reset(); p.cover.Reset(); p.coverSize = 0;
        check(p.wic->CreateBitmap(w, whole, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &p.bitmap), "no picture");
        check(p.d2d->CreateWicBitmapRenderTarget(p.bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE), &p.target), "no picture");
        p.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    width = w;
    height = high;

    p.readCover(t);
    p.target->BeginDraw();
    p.target->Clear(D2D1::ColorF(0, 0, 0, 0));
    if (hide != Hide::Left)
    {
        p.icons(t);
        p.drawCover();
        const auto white = p.solid(grey(255, 255, 255));
        const float x = p.left(242.1f), room = (rightSide ? p.right(1417 - 40) : w >= 900 * p.scale ? p.right(1804) : w - 40 * p.scale) - x;
        p.write(wide(t.title), 32, x, 934.1f, room, white.Get());
        p.write(wide(t.details), 24, x, 973.8f, room, white.Get());
    }
    if (rightSide) p.details(t, position, done);
    check(p.target->EndDraw(), "drawing failed");

    // Everything has a soft shadow below it to the right, which is seen when the Earth is behind it.
    std::vector<std::uint8_t> drawn(size_t(w) * whole * 4);
    check(p.bitmap->CopyPixels(nullptr, w * 4, UINT(drawn.size()), drawn.data()), "no picture");
    const int radius = std::max(1, int(std::lround(2.5f * p.scale))), sx = int(std::lround(3 * p.scale)), sy = int(std::lround(4 * p.scale));
    std::vector<float> across(size_t(w) * whole), shadow(size_t(w) * whole);
    for (int y = 0; y < whole; y++)
    {
        float sum = 0;
        for (int x = -radius; x < w; x++)
        {
            if (x + radius < w) sum += drawn[(size_t(y) * w + x + radius) * 4 + 3];
            if (x - radius - 1 >= 0) sum -= drawn[(size_t(y) * w + x - radius - 1) * 4 + 3];
            if (x >= 0) across[size_t(y) * w + x] = sum;
        }
    }
    const float strength = 0.85f / 255 / ((radius * 2 + 1) * (radius * 2 + 1));
    for (int x = 0; x < w; x++)
    {
        float sum = 0;
        for (int y = -radius; y < whole; y++)
        {
            if (y + radius < whole) sum += across[size_t(y + radius) * w + x];
            if (y - radius - 1 >= 0) sum -= across[size_t(y - radius - 1) * w + x];
            if (y >= 0) shadow[size_t(y) * w + x] = sum * strength;
        }
    }
    pixels.resize(size_t(w) * high * 4);
    for (int y = 0; y < high; y++)
        for (int x = 0; x < w; x++)
        {
            const int from = y + whole - high;
            const std::uint8_t* c = &drawn[(size_t(from) * w + x) * 4];   // BGRA, premultiplied
            const float a = c[3] / 255.0f, s = x >= sx && from >= sy ? std::max(0.0f, shadow[size_t(from - sy) * w + x - sx]) : 0;
            const float all = a + (1 - a) * s;
            std::uint8_t* to = &pixels[(size_t(y) * w + x) * 4];
            for (int i = 0; i < 3; i++) to[i] = std::uint8_t(all > 0 ? std::min(255.0f, c[2 - i] / all + 0.5f) : 0);
            to[3] = std::uint8_t(std::min(255.0f, all * 255 + 0.5f));
        }
    return true;
}
