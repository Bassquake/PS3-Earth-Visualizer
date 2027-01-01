// The panel in foobar2000: its window, menu and keys. engine.cpp draws the Earth in it.

#include <SDK/foobar2000.h>

#include <commdlg.h>
#include <windowsx.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "engine.h"

DECLARE_COMPONENT_VERSION("PS3 Earth", EARTH_VERSION,
    "The Earth visualizer of the PlayStation 3's music player, drawn with its own shaders.\n"
    "It needs the file earth.qrc from your own PS3 firmware.\n\n"
    "Not made or endorsed by Sony.");
VALIDATE_COMPONENT_FILENAME("foo_ps3_earth.dll");

namespace
{
constexpr GUID ElementId = { 0x5f0c1d8e, 0x3b7a, 0x4c62, { 0x9e, 0x14, 0x7d, 0x2a, 0x86, 0xc3, 0x51, 0xbf } };
constexpr wchar_t ClassName[] = L"PS3EarthPanel";

std::wstring wide(const std::string& s)
{
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
std::string narrow(const std::wstring& w)
{
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}

// ---- the track ----

cfg_int hidden({ 0x4d90e3b7, 0x1c5a, 0x4f86, { 0xb2, 0x6e, 0x57, 0x08, 0xca, 0x93, 0x1d, 0xf4 } }, 0);   // a Hide

cfg_bool shotPerTrack({ 0xc1a7046d, 0x3e98, 0x45f2, { 0x97, 0x2b, 0x60, 0xde, 0x14, 0xb8, 0x73, 0x0c } }, true);

cfg_bool moon({ 0x7e25b9d4, 0x60f3, 0x4c1a, { 0x8d, 0x47, 0xe1, 0x3b, 0x9a, 0x52, 0xc6, 0x08 } }, false);

void setMoon(bool show)
{
    moon = show;
    engine::showMoon(show);
}

cfg_bool randomOrder({ 0x18c3082b, 0x1d62, 0x41b4, { 0xb2, 0xb0, 0x59, 0xca, 0xf3, 0x2f, 0x6b, 0xea } }, false);   // of the shots

void setRandom(bool random)
{
    randomOrder = random;
    engine::setRandom(random);
}

void setHidden(int hide)
{
    hidden = hide & int(Hide::Both);
    engine::setHidden(Hide(int(hidden.get())));
}

// First the right side goes, then the left side too, and then both come back.
void hideNext()
{
    const Hide now = Hide(int(hidden.get()));
    setHidden(int(now == Hide::Nothing ? Hide::Right : now == Hide::Both ? Hide::Nothing : Hide::Both));
}

std::string format(titleformat_object::ptr& script, const char* code)
{
    if (script.is_empty()) titleformat_compiler::get()->compile_safe(script, code);
    pfc::string8 text;
    playback_control::get()->playback_format_title(nullptr, text, script, nullptr, playback_control::display_level_all);
    return text.get_ptr();
}

// ---- its cover ----
// foobar2000 itself prefers a picture named like the song, which can be a drawing of its waveform. So this looks first in the song,
// then for the usual names beside it, and only then takes what foobar2000 has found.

using Cover = std::shared_ptr<const std::vector<std::uint8_t>>;
Cover ownCover;             // found by readCover
bool coverRead = true;      // it has finished
unsigned coverSearch = 0;   // the newest search; older ones no longer count

Cover copyArt(const album_art_data::ptr& art)
{
    if (art.is_empty() || !art->get_size()) return nullptr;
    const auto* bytes = static_cast<const std::uint8_t*>(art->get_ptr());
    return std::make_shared<std::vector<std::uint8_t>>(bytes, bytes + art->get_size());
}

Cover findCover(const std::string& path, abort_callback& abort)
{
    try
    {
        album_art_extractor_instance::ptr inside;
        album_art_data::ptr art;
        inside = album_art_extractor::g_open(nullptr, path.c_str(), abort);
        if (inside.is_valid() && inside->query(album_art_ids::cover_front, art, abort)) if (Cover c = copyArt(art)) return c;
    }
    catch (const exception_aborted&) { throw; }
    catch (const std::exception&) {}   // none inside
    if (path.rfind("file", 0) != 0) return nullptr;   // on the internet, or in an archive
    const std::string folder = path.substr(0, path.find_last_of("\\/") + 1);
    for (const char* name : { "cover", "folder", "front", "albumart", "album" })
        for (const char* kind : { ".jpg", ".jpeg", ".png", ".webp" })
            try
            {
                const std::string picture = folder + name + kind;
                if (!filesystem::g_exists(picture.c_str(), abort)) continue;
                file::ptr f;
                filesystem::g_open_read(f, picture.c_str(), abort);
                const t_filesize size = f->get_size_ex(abort);
                if (size == 0 || size > 64 * 1024 * 1024) continue;
                std::vector<std::uint8_t> bytes(static_cast<size_t>(size));
                f->read_object(bytes.data(), bytes.size(), abort);
                return std::make_shared<std::vector<std::uint8_t>>(std::move(bytes));
            }
            catch (const exception_aborted&) { throw; }
            catch (const std::exception&) {}
    return nullptr;
}

void updateTrack();

void readCover(const metadb_handle_ptr& song)
{
    coverRead = false;
    const unsigned search = ++coverSearch;
    const std::string path = song->get_path();
    fb2k::splitTask([search, path]
    {
        Cover found;
        try { found = findCover(path, fb2k::mainAborter()); }
        catch (const std::exception&) { if (fb2k::mainAborter().is_aborting()) return; }
        fb2k::inMainThread([search, found]
        {
            if (search != coverSearch) return;
            ownCover = found;
            coverRead = true;
            updateTrack();
        });
    });
}

// Tells the engine what is playing. Called on foobar2000's main thread, once a second and when something changes.
void updateTrack()
{
    static titleformat_object::ptr title, details, codec;
    static album_art_data::ptr art;
    static Cover other, cover;
    Track t;
    const auto playback = playback_control::get();
    t.playing = playback->is_playing();
    if (t.playing)
    {
        t.paused = playback->is_paused();
        t.position = playback->playback_get_position();
        t.length = std::max(0.0, playback->playback_get_length_ex());
        t.title = format(title, "%title%");
        t.details = format(details, "[%artist%][$if($and(%artist%,%album%), / ,)%album%]");
        t.format = format(codec, "$upper(%codec%)");
        t.format = t.format == "?" ? "" : t.format.substr(0, t.format.find(' '));
        const auto playlists = playlist_manager::get();
        size_t playlist = 0, index = 0;
        if (playlists->get_playing_item_location(&playlist, &index)) { t.number = index + 1; t.count = playlists->playlist_get_item_count(playlist); }
        const std::string order = playlists->playback_order_get_name(playlists->playback_order_get_active());
        if (order.rfind("Repeat", 0) == 0) t.repeat = order.find("track") != std::string::npos ? Track::RepeatOne : Track::RepeatAll;
        t.shuffle = order.rfind("Shuffle", 0) == 0 || order.rfind("Random", 0) == 0;
        const album_art_data::ptr now = now_playing_album_art_notify_manager::get()->current();
        if (!album_art_data::equals(now, art) || now.is_empty() != art.is_empty())
        {
            art = now;
            other = copyArt(now);
        }
        if (coverRead) cover = ownCover ? ownCover : other;   // until then the last one stays
        t.cover = cover;
    }
    engine::setTrack(t);
}

class Playback : public play_callback_static
{
public:
    unsigned get_flags() override { return flag_on_playback_all; }
    void on_playback_starting(play_control::t_track_command, bool) override {}
    void on_playback_new_track(metadb_handle_ptr song) override
    {
        if (shotPerTrack && last.is_valid() && last != song) engine::act(engine::Action::NewTrack);
        last = song;
        readCover(song);
        updateTrack();
    }
    void on_playback_stop(play_control::t_stop_reason reason) override { if (reason != play_control::stop_reason_starting_another) { last.release(); updateTrack(); } }
    void on_playback_seek(double) override { updateTrack(); }
    void on_playback_pause(bool) override { updateTrack(); }
    void on_playback_edited(metadb_handle_ptr song) override { readCover(song); updateTrack(); }
    void on_playback_dynamic_info(const file_info&) override {}
    void on_playback_dynamic_info_track(const file_info&) override { updateTrack(); }
    void on_playback_time(double) override { updateTrack(); }
    void on_volume_change(float) override {}
private:
    metadb_handle_ptr last;   // none after stopping
};
play_callback_static_factory_t<Playback> playbackFactory;

class Order : public playlist_callback_static
{
public:
    unsigned get_flags() override { return flag_on_playback_order_changed; }
    void on_items_added(t_size, t_size, const pfc::list_base_const_t<metadb_handle_ptr>&, const bit_array&) override {}
    void on_items_reordered(t_size, const t_size*, t_size) override {}
    void on_items_removing(t_size, const bit_array&, t_size, t_size) override {}
    void on_items_removed(t_size, const bit_array&, t_size, t_size) override {}
    void on_items_selection_change(t_size, const bit_array&, const bit_array&) override {}
    void on_item_focus_change(t_size, t_size, t_size) override {}
    void on_items_modified(t_size, const bit_array&) override {}
    void on_items_modified_fromplayback(t_size, const bit_array&, play_control::t_display_level) override {}
    void on_items_replaced(t_size, const bit_array&, const pfc::list_base_const_t<t_on_items_replaced_entry>&) override {}
    void on_item_ensure_visible(t_size, t_size) override {}
    void on_playlist_activate(t_size, t_size) override {}
    void on_playlist_created(t_size, const char*, t_size) override {}
    void on_playlists_reorder(const t_size*, t_size) override {}
    void on_playlists_removing(const bit_array&, t_size, t_size) override {}
    void on_playlists_removed(const bit_array&, t_size, t_size) override {}
    void on_playlist_renamed(t_size, const char*, t_size) override {}
    void on_default_format_changed() override {}
    void on_playback_order_changed(t_size) override { updateTrack(); }
    void on_playlist_locked(t_size, bool) override {}
};
service_factory_single_t<Order> orderFactory;

// ---- the panel ----

// The component's own folder has its shaders and the setup scripts. What is made from earth.qrc goes to the profile instead,
// because an update of the component replaces its folder.
void configureOnce()
{
    static bool done = false;
    if (done) return;
    done = true;
    std::wstring own(32768, 0);
    own.resize(GetModuleFileNameW(core_api::get_my_instance(), own.data(), DWORD(own.size())));
    own.resize(own.rfind(L'\\') + 1);
    pfc::string8 profile;
    filesystem::g_get_native_path(core_api::get_profile_path(), profile);
    engine::configure(narrow(own), std::string(profile.get_ptr()) + "\\ps3-earth-data\\");
    setHidden(int(hidden.get()));
    setMoon(moon);
        setRandom(randomOrder);
    updateTrack();
}

class Panel : public ui_element_instance
{
public:
    Panel(HWND parent, ui_element_config::ptr c, ui_element_instance_callback_ptr cb) : config(c), callback(cb)
    {
        configureOnce();
        static const ATOM atom = []
        {
            WNDCLASSW c{};
            c.style = CS_DBLCLKS;
            c.lpfnWndProc = message;
            c.hInstance = core_api::get_my_instance();
            c.lpszClassName = ClassName;
            return RegisterClassW(&c);
        }();
        (void)atom;
        window = CreateWindowExW(0, ClassName, L"PS3 Earth", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, core_api::get_my_instance(), this);
        if (!window) throw exception_win32(GetLastError());
    }
    ~Panel() { if (window) DestroyWindow(window); }

    fb2k::hwnd_t get_wnd() override { return window; }
    void set_configuration(ui_element_config::ptr data) override { config = data; }
    ui_element_config::ptr get_configuration() override { return config; }
    GUID get_guid() override { return ElementId; }
    GUID get_subclass() override { return ui_element_subclass_playback_visualisation; }
    void notify(const GUID& what, t_size, const void*, t_size) override
    {
        if (what == ui_element_notify_colors_changed || what == ui_element_notify_font_changed) InvalidateRect(window, nullptr, TRUE);
    }

private:
    HWND window = nullptr;
    ui_element_config::ptr config;
    const ui_element_instance_callback_ptr callback;
    bool dragging = false;
    POINT from{};            // where the mouse was last
    POINT seen{ -1, -1 };    // the same, also without dragging
    ULONGLONG moved = 0;     // when it was moved
    bool idle = false;       // it is over the picture and has not moved for a while, so it is hidden

    // Hides the mouse pointer over the free camera when nobody has moved it for three seconds.
    void hidePointer(HWND w)
    {
        if (!canDrag(w)) { idle = false; return; }
        POINT at;
        if (idle || dragging || GetTickCount64() - moved < 3000 || !GetCursorPos(&at)) return;
        const HWND under = WindowFromPoint(at);
        if (under != w && !IsChild(w, under)) return;   // over a menu or another window
        idle = true;
        SetCursor(nullptr);
    }

    static LRESULT CALLBACK message(HWND w, UINT m, WPARAM wp, LPARAM lp)
    {
        if (m == WM_NCCREATE)
        {
            Panel* p = static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            p->window = w;
            SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(p));
        }
        Panel* p = reinterpret_cast<Panel*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!p) return DefWindowProcW(w, m, wp, lp);
        if (m == WM_NCDESTROY)
        {
            p->window = nullptr;
            SetWindowLongPtrW(w, GWLP_USERDATA, 0);
            return DefWindowProcW(w, m, wp, lp);
        }
        return p->handle(w, m, wp, lp);
    }

    // p must not be used after anything that may close the panel, such as leaving fullscreen.
    LRESULT handle(HWND w, UINT m, WPARAM wp, LPARAM lp)
    {
        switch (m)
        {
        case WM_CREATE: engine::add(w); SetTimer(w, 1, 20000, nullptr); SetTimer(w, 2, 500, nullptr); return 0;
        case WM_DESTROY: engine::remove(w); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: paint(w); return 0;
        case WM_SIZE: case engine::Changed: InvalidateRect(w, nullptr, FALSE); return 0;
        case WM_TIMER:
            if (wp == 2) hidePointer(w);
            else if (fullscreen(w)) SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            return 0;
        case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
        case WM_SETCURSOR:
            if (LOWORD(lp) != HTCLIENT || engine::info().status != engine::Status::Running) break;
            if (canDrag(w)) SetCursor(idle ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
            else if (fullscreen(w)) SetCursor(nullptr);
            else break;
            return TRUE;
        case WM_LBUTTONDOWN:
            SetFocus(w);
            click(w);
            if (!canDrag(w) || callback->is_edit_mode_enabled()) return 0;
            SetCapture(w);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            dragging = true;
            idle = false;
            from = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            return 0;
        case WM_MOUSEMOVE:
            // Windows also sends this when the mouse has not moved
            if (GET_X_LPARAM(lp) != seen.x || GET_Y_LPARAM(lp) != seen.y)
            {
                seen = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                moved = GetTickCount64();
                if (idle) { idle = false; if (canDrag(w)) SetCursor(LoadCursorW(nullptr, IDC_ARROW)); }
            }
            if (dragging)
            {
                RECT r;
                GetClientRect(w, &r);
                const POINT to{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                const float high = float(std::max(1L, r.bottom));
                engine::drag((to.x - from.x) / high, (to.y - from.y) / high);
                from = to;
            }
            return 0;
        case WM_LBUTTONUP: moved = GetTickCount64(); if (dragging) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: dragging = false; return 0;
        case WM_MOUSEWHEEL:
            if (!canDrag(w)) break;
            engine::zoom(float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA);
            return 0;
        case WM_LBUTTONDBLCLK: toggleFullscreen(); return 0;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (key(w, wp, m == WM_KEYDOWN && !(lp & (1 << 30)))) return 0;
            break;
        case WM_CONTEXTMENU:
            if (callback->is_edit_mode_enabled()) break;   // foobar2000 has a menu of its own then
            menu(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        }
        return DefWindowProcW(w, m, wp, lp);
    }

    static bool canDrag(HWND w)
    {
        const engine::Info info = engine::info();
        return info.status == engine::Status::Running && info.free && info.shownIn == w;
    }

    static bool fullscreen(HWND w)
    {
        const HWND top = GetAncestor(w, GA_ROOT);
        if (top == core_api::get_main_window()) return false;
        RECT r;
        MONITORINFO monitor{ sizeof monitor };
        return GetWindowRect(top, &r) && GetMonitorInfoW(MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST), &monitor) && EqualRect(&r, &monitor.rcMonitor);
    }
    static void toggleFullscreen()
    {
        ui_element_common_methods_v2::ptr methods;
        if (ui_element_common_methods_v2::tryGet(methods)) methods->toggle_fullscreen(ElementId, core_api::get_main_window());
    }

    static bool key(HWND w, WPARAM k, bool first)
    {
        const bool plain = GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0;
        if (keyboard_shortcut_manager_v2::get()->on_keydown_auto(k)) return true;   // the user's own shortcuts come first
        if (!plain || !first) return false;
        if (k == 'F' || (k == VK_ESCAPE && fullscreen(w))) toggleFullscreen();
        else if (k == 'N') engine::act(engine::Action::Next);
        else if (k == 'S') engine::act(engine::Action::Restart);
        else if (k == 'C') engine::act(engine::Action::Path);
        else if (k == 'D') engine::act(engine::Action::Free);
        else if (k == 'U') engine::act(engine::Action::Sun);
        else if (k == 'P') engine::act(engine::Action::Pause);
        else if (k == 'R') setRandom(!randomOrder);
        else if (k == 'M') setMoon(!moon);
        else if (k == 'I') hideNext();
        else return false;
        return true;
    }

    static void click(HWND w)
    {
        const engine::Info info = engine::info();
        if (info.status == engine::Status::NeedsFiles || (info.status == engine::Status::Failed && !info.prepared)) choose(w);
        else if (info.status == engine::Status::Failed) engine::retry();
        else if (info.shownIn != w) engine::prefer(w);
    }

    static void choose(HWND w)
    {
        const std::string file = ask(w, L"earth.qrc\0*.qrc\0All files\0*.*\0", L"Choose earth.qrc from your PS3 firmware (dev_flash\\vsh\\resource\\qgl)");
        if (!file.empty()) engine::prepare(file);
    }
    static void chooseFont(HWND w)
    {
        const std::string file = ask(w, L"PS3 font\0SCE-PS3-RD-R-LATIN*.TTF\0Fonts\0*.ttf;*.otf\0", L"Choose SCE-PS3-RD-R-LATIN2.TTF from your PS3 firmware (dev_flash\\data\\font)");
        if (!file.empty()) engine::setFont(file);
    }

    // Returns nothing if the user cancels.
    static std::string ask(HWND w, const wchar_t* kinds, const wchar_t* title)
    {
        std::wstring file(32768, 0);
        OPENFILENAMEW o{ sizeof o };
        o.hwndOwner = GetAncestor(w, GA_ROOT);
        o.lpstrFilter = kinds;
        o.lpstrFile = file.data();
        o.nMaxFile = DWORD(file.size());
        o.lpstrTitle = title;
        o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        return GetOpenFileNameW(&o) ? narrow(file.c_str()) : "";
    }

    static void menu(HWND w, int x, int y)
    {
        if (x == -1 && y == -1)   // from the keyboard
        {
            RECT r;
            GetWindowRect(w, &r);
            x = (r.left + r.right) / 2; y = (r.top + r.bottom) / 2;
        }
        const engine::Info info = engine::info();
        const UINT running = info.status == engine::Status::Running ? MF_ENABLED : MF_GRAYED;
        enum { Full = 1, Next, Restart, Path, Free, Sun, Pause, PerTrack, Random, Moon, Choose, Font, Left, Right };
        HMENU m = CreatePopupMenu();
        if (!info.prepared && info.status != engine::Status::Preparing && info.status != engine::Status::Starting)
        {
            AppendMenuW(m, MF_STRING, Choose, L"Choose earth.qrc...");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(m, MF_STRING | (fullscreen(w) ? MF_CHECKED : 0), Full, L"Fullscreen\tF");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | running, Restart, L"Start sequence of 30 shots\tS");
        AppendMenuW(m, MF_STRING | running | (info.path ? MF_CHECKED : 0), Path, L"Start continuous 3 minute flight\tC");
        AppendMenuW(m, MF_STRING | running, Next, L"Next shot\tN");
        AppendMenuW(m, MF_STRING | (randomOrder ? MF_CHECKED : 0), Random, L"Random\tR");
        AppendMenuW(m, MF_STRING | (shotPerTrack ? MF_CHECKED : 0), PerTrack, L"Next shot when the track changes");
        AppendMenuW(m, MF_STRING | running | (info.free ? MF_CHECKED : 0), Free, L"Drag to move the view\tD");
        AppendMenuW(m, MF_STRING | (info.free ? running : MF_GRAYED) | (info.sun ? MF_CHECKED : 0), Sun, L"Drag to move the sun instead\tU");
        AppendMenuW(m, MF_STRING | (info.free ? MF_GRAYED : running) | (info.paused ? MF_CHECKED : 0), Pause, L"Pause\tP");
        AppendMenuW(m, MF_STRING | (moon ? MF_CHECKED : 0), Moon, L"Show moon\tM");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        HMENU track = CreatePopupMenu();
        const int hides = int(hidden.get());
        AppendMenuW(track, MF_STRING | (hides & int(Hide::Left) ? 0 : MF_CHECKED), Left, L"Icons, cover and title");
        AppendMenuW(track, MF_STRING | (hides & int(Hide::Right) ? 0 : MF_CHECKED), Right, L"Time and details");
        AppendMenuW(track, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(track, MF_STRING | running, Font, info.font ? L"Change the font..." : L"Use the PS3's font...");
        AppendMenuW(m, MF_POPUP, UINT_PTR(track), L"Track details\tI");
        const int chosen = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, x, y, 0, w, nullptr);
        DestroyMenu(m);
        switch (chosen)
        {
        case Full: toggleFullscreen(); break;
        case Next: engine::act(engine::Action::Next); break;
        case Restart: engine::act(engine::Action::Restart); break;
        case Path: engine::act(engine::Action::Path); break;
        case Free: engine::act(engine::Action::Free); break;
        case Sun: engine::act(engine::Action::Sun); break;
        case Pause: engine::act(engine::Action::Pause); break;
        case PerTrack: shotPerTrack = !shotPerTrack; break;
        case Random: setRandom(!randomOrder); break;
        case Moon: setMoon(!moon); break;
        case Choose: choose(w); break;
        case Font: chooseFont(w); break;
        case Left: setHidden(hides ^ int(Hide::Left)); break;
        case Right: setHidden(hides ^ int(Hide::Right)); break;
        }
    }

    // Only seen while there is no picture over it.
    void paint(HWND w)
    {
        const engine::Info info = engine::info();
        std::string text;
        switch (info.status)
        {
        case engine::Status::Starting: text = "PS3 Earth is starting..."; break;
        case engine::Status::NeedsFiles: text = "PS3 Earth needs the file earth.qrc from your own PS3 firmware.\n\nClick here to choose it."; break;
        case engine::Status::Preparing: text = "Preparing the files from your earth.qrc.\nThis is only needed once.\n\nStep " + info.text; break;
        case engine::Status::Failed: text = info.text + "\n\nClick here to " + (info.prepared ? "try again." : "choose earth.qrc."); break;
        case engine::Status::Running: if (info.shownIn && info.shownIn != w) text = "The Earth is in another panel.\n\nClick here to show it in this one."; break;
        }
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT all;
        GetClientRect(w, &all);
        const bool black = info.status == engine::Status::Running && text.empty();
        HBRUSH back = CreateSolidBrush(black ? 0 : callback->query_std_color(ui_color_background));
        FillRect(dc, &all, back);
        DeleteObject(back);
        if (!text.empty())
        {
            const std::wstring t = wide(text);
            const HGDIOBJ old = SelectObject(dc, callback->query_font_ex(ui_font_default));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, callback->query_std_color(ui_color_text));
            RECT r = { 0, 0, std::max(1L, all.right - 16), 0 };
            constexpr UINT flags = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
            DrawTextW(dc, t.c_str(), int(t.size()), &r, flags | DT_CALCRECT);
            RECT at = { 8, std::max(0L, (all.bottom - r.bottom) / 2), std::max(9L, all.right - 8), all.bottom };
            DrawTextW(dc, t.c_str(), int(t.size()), &at, flags);
            SelectObject(dc, old);
        }
        EndPaint(w, &ps);
    }
};

class Element : public ui_element_v2
{
public:
    GUID get_guid() override { return ElementId; }
    GUID get_subclass() override { return ui_element_subclass_playback_visualisation; }
    void get_name(pfc::string_base& out) override { out = "PS3 Earth"; }
    ui_element_instance_ptr instantiate(fb2k::hwnd_t parent, ui_element_config::ptr cfg, ui_element_instance_callback_ptr callback) override
    {
        return new service_impl_t<Panel>(parent, cfg, callback);
    }
    ui_element_config::ptr get_default_configuration() override { return ui_element_config::g_create_empty(ElementId); }
    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
    bool get_description(pfc::string_base& out) override { out = "The Earth visualizer of the PlayStation 3."; return true; }
    t_uint32 get_flags() override { return KFlagsVisualisation; }
    bool bump() override { return false; }
    bool get_popup_specs(ui_size& size, pfc::string_base& title) override { size = { 960, 540 }; title = "PS3 Earth"; return true; }
};
service_factory_single_t<Element> element;

class Quit : public initquit
{
public:
    void on_init() override { art = now_playing_album_art_notify_manager::get()->add([](album_art_data::ptr) { updateTrack(); }); }
    void on_quit() override
    {
        if (art) now_playing_album_art_notify_manager::get()->remove(art);
        engine::quit();
    }
private:
    now_playing_album_art_notify* art = nullptr;
};
service_factory_single_t<Quit> quitter;
}
