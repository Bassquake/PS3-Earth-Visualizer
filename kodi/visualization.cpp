// The Kodi add-on: a music visualization that shows the Earth. engine.cpp draws it, and this puts the pictures on Kodi's screen.

#include <kodi/addon-instance/Visualization.h>
#include <kodi/General.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <chrono>
#include <cstring>
#include <functional>
#include <sstream>

#include "clock.h"
#include "engine.h"

using Microsoft::WRL::ComPtr;

namespace
{
const char Shaders[] = R"(
Texture2D picture : register(t0);
SamplerState smooth : register(s0);
struct Corner { float4 position : SV_Position; float2 at : TEXCOORD0; };
Corner vertex(uint i : SV_VertexID)
{
    Corner c;
    c.at = float2((i << 1) & 2, i & 2);
    c.position = float4(c.at * float2(2, -2) + float2(-1, 1), 0, 1);
    return c;
}
float4 pixel(Corner c) : SV_Target { return float4(picture.Sample(smooth, c.at).rgb, 1); }
)";

std::string folder(std::string path)
{
    for (char& c : path) if (c == '\\') c = '/';
    if (path.empty() || path.back() != '/') path += '/';
    return path;
}

// Kodi often unloads the add-on between two tracks. This stays in Kodi's own environment meanwhile, not on the disk.
constexpr wchar_t MemoryName[] = L"PS3_EARTH_PLACE";
struct Memory
{
    unsigned long long tags = 0, file = 0;      // of the last track, or 0
    unsigned long long stepped = 0, stopped = 0; // when, in milliseconds since Windows started
    Place place;

    void save() const
    {
        std::wostringstream out;
        out << tags << L' ' << file << L' ' << stepped << L' ' << stopped << L' ' << place.flight << L' ' << place.shot << L' ' << place.time << L' ' << place.shuffle;
        SetEnvironmentVariableW(MemoryName, out.str().c_str());
    }
    // Only if it was a moment ago: later the show starts from the beginning.
    static Memory load()
    {
        wchar_t text[256];
        const DWORD n = GetEnvironmentVariableW(MemoryName, text, 256);
        Memory m;
        if (n == 0 || n >= 256) return m;
        std::wistringstream in(text);
        in >> m.tags >> m.file >> m.stepped >> m.stopped >> m.place.flight >> m.place.shot >> m.place.time >> m.place.shuffle;
        return in && GetTickCount64() - m.stopped < 10000 ? m : Memory();
    }
};

// Puts pictures on Kodi's screen with its own Direct3D 11.
class Screen
{
public:
    bool init(void* hardware)
    {
        auto* unknown = static_cast<IUnknown*>(hardware);   // Kodi gives its context
        if (!unknown || FAILED(unknown->QueryInterface(IID_ID3D11DeviceContext, reinterpret_cast<void**>(context.ReleaseAndGetAddressOf())))) return false;
        context->GetDevice(&device);
        ComPtr<ID3DBlob> v, p;
        if (FAILED(D3DCompile(Shaders, sizeof Shaders - 1, nullptr, nullptr, nullptr, "vertex", "vs_4_0", 0, 0, &v, nullptr))) return false;
        if (FAILED(D3DCompile(Shaders, sizeof Shaders - 1, nullptr, nullptr, nullptr, "pixel", "ps_4_0", 0, 0, &p, nullptr))) return false;
        if (FAILED(device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vertex))) return false;
        if (FAILED(device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &pixel))) return false;
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        if (FAILED(device->CreateSamplerState(&s, &sampler))) return false;
        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_SOLID;
        r.CullMode = D3D11_CULL_NONE;
        r.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&r, &raster))) return false;
        D3D11_DEPTH_STENCIL_DESC d{};   // no depth and no stencil
        d.DepthFunc = D3D11_COMPARISON_ALWAYS;
        return SUCCEEDED(device->CreateDepthStencilState(&d, &depth));
    }

    bool upload(const Picture& p)
    {
        if (!texture || p.w != w || p.h != h)
        {
            texture.Reset(); view.Reset();
            D3D11_TEXTURE2D_DESC t{};
            t.Width = p.w; t.Height = p.h;
            t.MipLevels = t.ArraySize = t.SampleDesc.Count = 1;
            t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            t.Usage = D3D11_USAGE_DYNAMIC;
            t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            t.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device->CreateTexture2D(&t, nullptr, &texture))) return false;
            if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view))) { texture.Reset(); return false; }
            w = p.w; h = p.h;
        }
        D3D11_MAPPED_SUBRESOURCE to;
        if (FAILED(context->Map(texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &to))) return false;
        for (int y = 0; y < h; y++)
            std::memcpy(static_cast<char*>(to.pData) + size_t(to.RowPitch) * y, p.pixels.data() + size_t(w) * 4 * y, size_t(w) * 4);
        context->Unmap(texture.Get(), 0);
        return true;
    }

    // Leaves everything of Kodi's as it was.
    void draw(int x, int y, int width, int height)
    {
        if (!view) return;
        ComPtr<ID3D11InputLayout> oldLayout;
        ComPtr<ID3D11VertexShader> oldVertex;
        ComPtr<ID3D11PixelShader> oldPixel;
        ComPtr<ID3D11ShaderResourceView> oldView;
        ComPtr<ID3D11SamplerState> oldSampler;
        ComPtr<ID3D11RasterizerState> oldRaster;
        ComPtr<ID3D11DepthStencilState> oldDepth;
        ComPtr<ID3D11BlendState> oldBlend;
        D3D11_PRIMITIVE_TOPOLOGY oldTopology;
        UINT stencil = 0, mask = 0, count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        float factor[4];
        D3D11_VIEWPORT oldPorts[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        context->IAGetInputLayout(&oldLayout);
        context->IAGetPrimitiveTopology(&oldTopology);
        context->VSGetShader(&oldVertex, nullptr, nullptr);
        context->PSGetShader(&oldPixel, nullptr, nullptr);
        context->PSGetShaderResources(0, 1, &oldView);
        context->PSGetSamplers(0, 1, &oldSampler);
        context->RSGetState(&oldRaster);
        context->RSGetViewports(&count, oldPorts);
        context->OMGetDepthStencilState(&oldDepth, &stencil);
        context->OMGetBlendState(&oldBlend, factor, &mask);

        const D3D11_VIEWPORT port{ float(x), float(y), float(width), float(height), 0, 1 };
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->PSSetShaderResources(0, 1, view.GetAddressOf());
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
        context->RSSetState(raster.Get());
        context->RSSetViewports(1, &port);
        context->OMSetDepthStencilState(depth.Get(), 0);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->Draw(3, 0);

        context->IASetInputLayout(oldLayout.Get());
        context->IASetPrimitiveTopology(oldTopology);
        context->VSSetShader(oldVertex.Get(), nullptr, 0);
        context->PSSetShader(oldPixel.Get(), nullptr, 0);
        context->PSSetShaderResources(0, 1, oldView.GetAddressOf());
        context->PSSetSamplers(0, 1, oldSampler.GetAddressOf());
        context->RSSetState(oldRaster.Get());
        context->RSSetViewports(count, oldPorts);
        context->OMSetDepthStencilState(oldDepth.Get(), stencil);
        context->OMSetBlendState(oldBlend.Get(), factor, mask);
    }

private:
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    int w = 0, h = 0;
};
}

class ATTR_DLL_LOCAL Visualization : public kodi::addon::CAddonBase, public kodi::addon::CInstanceVisualization
{
public:
    Visualization() : engine(folder(kodi::addon::GetAddonPath()), folder(kodi::addon::GetUserPath()))
    {
        memory = Memory::load();
        engine.go(memory.place);
    }

    bool Start(int, int, int, const std::string& file) override
    {
        settings.qrc = kodi::addon::GetSettingString("qrc");
        settings.moon = kodi::addon::GetSettingBoolean("moon", false);
        settings.random = kodi::addon::GetSettingBoolean("random", false);
        settings.stars = kodi::addon::GetSettingFloat("stars", 2);
        settings.maxHeight = kodi::addon::GetSettingInt("height", 1080);
        perTrack = kodi::addon::GetSettingBoolean("pertrack", true);
        screen = std::make_unique<Screen>();
        if (!screen->init(Device()))
        {
            kodi::Log(ADDON_LOG_ERROR, "Kodi's Direct3D 11 cannot be used");
            screen.reset();
            return false;
        }
        notice(memory.file, file);
        engine.left(Clock::Unknown);
        engine.start(Width(), Height(), settings);
        clock.start();
        drawn = shown = 0;
        return true;
    }

    void Stop() override
    {
        clock.stop();
        engine.stop();
        screen.reset();
        memory.place = engine.place();
        memory.stopped = GetTickCount64();
        memory.save();
        // The first picture comes after loading, so the time starts there.
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
        if (drawn > 1) kodi::Log(ADDON_LOG_INFO, "%d pictures of %dx%d for %d of Kodi's in %.1f seconds, up to shot %d", drawn, picture.w, picture.h, shown, seconds, memory.place.shot);
    }

    void Render() override
    {
        if (!screen) return;
        const std::string problem = engine.problem();
        if (!problem.empty())
        {
            kodi::Log(ADDON_LOG_ERROR, "%s", problem.c_str());
            kodi::QueueNotification(QUEUE_ERROR, "PS3 Earth", problem);
        }
        engine.left(perTrack ? clock.left() : Clock::Unknown);
        if (engine.take(picture))
        {
            if (drawn++ == 0) first = std::chrono::steady_clock::now();
            screen->upload(picture);
        }
        if (drawn) shown++;
        screen->draw(X(), Y(), Width(), Height());
    }

    ADDON_STATUS SetSetting(const std::string& name, const kodi::addon::CSettingValue& value) override
    {
        if (name == "qrc") settings.qrc = value.GetString();
        else if (name == "moon") settings.moon = value.GetBoolean();
        else if (name == "random") settings.random = value.GetBoolean();
        else if (name == "stars") settings.stars = value.GetFloat();
        else if (name == "height") settings.maxHeight = value.GetInt();
        else if (name == "pertrack") perTrack = value.GetBoolean();
        engine.set(settings);
        return ADDON_STATUS_OK;
    }

    // Kodi also calls this for the track that is on when the add-on starts, and can repeat itself.
    bool UpdateTrack(const kodi::addon::VisualizationTrack& t) override
    {
        const std::string now = t.GetTitle() + '\n' + t.GetArtist() + '\n' + t.GetAlbum() + '\n' + std::to_string(t.GetDisc()) + '\n' + std::to_string(t.GetTrack()) + '\n' + std::to_string(t.GetDuration());
        notice(memory.tags, now);
        return true;
    }

    bool GetPresets(std::vector<std::string>& presets) override
    {
        presets = { "Show", "Continuous 3 minute flight" };
        return true;
    }
    int GetActivePreset() override { return int(engine.showing()); }
    bool LoadPreset(int select) override
    {
        engine.show(select == 1 ? Engine::Show::Flight : Engine::Show::Shots);
        return true;
    }
    bool NextPreset() override { engine.step(1); return true; }    // the next shot
    bool PrevPreset() override { engine.step(-1); return true; }

private:
    // Goes to the next shot if this is another track than before. Kodi tells about a track by its tags and by its file name,
    // not always both, and tracks without tags all look the same. So both count, but only once.
    void notice(unsigned long long& last, const std::string& text)
    {
        const unsigned long long now = std::hash<std::string>()(text) | 1;
        const bool changed = last != 0 && now != last;
        last = now;
        if (!changed || !perTrack || GetTickCount64() - memory.stepped < 2000) return;
        memory.stepped = GetTickCount64();
        kodi::Log(ADDON_LOG_DEBUG, "next shot for the next track");
        engine.nextTrack();
    }

    Settings settings;
    Engine engine;
    Clock clock;
    std::unique_ptr<Screen> screen;
    Picture picture;
    bool perTrack = true;       // the next shot when the track changes
    Memory memory;
    int drawn = 0, shown = 0;   // for the log
    std::chrono::steady_clock::time_point first;
};

ADDONCREATOR(Visualization)
