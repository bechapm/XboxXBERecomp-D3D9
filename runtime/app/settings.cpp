// the settings file beside the exe
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "audio/acoustics.h"
#include "audio/audio.h"
#include "core/input.h"
#include "core/log.h"
#include "gpu/backend.h"

namespace app {

namespace {

const char* kModes[] = {"fullscreen", "borderless", "windowed"};
// by Renderer
const char* kRenderers[] = {"d3d11", "d3d12", "vulkan", "d3d9"};

// settings files before the renderer key had direct3d = 11 or 12
Renderer ParseRenderer(const toml::table& t, Renderer fallback) {
    std::string name = t["renderer"].value_or(std::string());
    for (uint32_t i = 0; i < std::size(kRenderers); i++) {
        if (name == kRenderers[i]) return Renderer(i);
    }
    if (auto old = t["direct3d"].value<int64_t>()) return *old == 11 ? Renderer::D3D11 : Renderer::D3D12;
    return fallback;
}

std::filesystem::path File() { return ExeDir() / kGame.settings; }

using Port = Settings::Port;
constexpr int kPorts = Settings::kPorts;

// "keyboard", "controllerN", both joined by '+', or "none"
std::string PortName(const Port& p) {
    std::string name = p.keyboard ? "keyboard" : "";
    if (p.pad >= 0) name += (name.empty() ? "controller" : "+controller") + std::to_string(p.pad + 1);
    return name.empty() ? "none" : name;
}

Port ParsePort(const std::string& name, Port fallback) {
    Port p;
    p.keyboard = name.find("keyboard") != std::string::npos;
    if (size_t at = name.find("controller"); at != std::string::npos && at + 10 < name.size()) {
        int n = name[at + 10] - '0';  // the digit after "controller"
        if (n >= 1 && n <= kPorts) p.pad = n - 1;
    }
    return p.keyboard || p.pad >= 0 || name == "none" ? p : fallback;
}

std::string PlayerKey(int port) { return "player" + std::to_string(port + 1); }

// a device sits on one port only, the first that names it; player 1 drives single player, so never empty
void LoadPlayers(const toml::table& t, Settings& s) {
    Port read[kPorts];
    for (int i = 0; i < kPorts; i++) {
        std::string name = t[PlayerKey(i)].value_or(PortName(s.players[i]));
        read[i] = ParsePort(name, s.players[i]);
        for (int j = 0; j < i; j++) {
            if (read[j].keyboard) read[i].keyboard = false;
            if (read[j].pad == read[i].pad) read[i].pad = -1;
        }
    }
    for (int i = 1; i < kPorts && !read[0].keyboard && read[0].pad < 0; i++) std::swap(read[0], read[i]);
    std::copy(std::begin(read), std::end(read), s.players);
}

}  // namespace

// Wine and Proton run Vulkan natively and Direct3D through a translation layer
Renderer DefaultRenderer() {
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) return Renderer::Vulkan;
    return gpu::D3D12Supported() ? Renderer::D3D12 : Renderer::D3D11;
}

Settings& Get() {
    static Settings s;
    return s;
}

bool GameKeepsPlayers() {
    static const bool keeps = [] {
        toml::table game;
        if (kGame.save) kGame.save(&game);
        return game.contains(PlayerKey(0));
    }();
    return keeps;
}

int KeyboardPort() {
    for (int port = 0; port < kPorts; port++)
        if (Get().players[port].keyboard) return port;
    return -1;
}

void Load() {
    Settings& s = Get();
    s.mouse_look = kGame.mouse_look;
    toml::table t;
    try {
        t = toml::parse_file(File().string());
    } catch (...) {
        input::LoadControls(nullptr);
        ApplyAcoustics();
        return;
    }
    s.monitor = t["monitor"].value_or(s.monitor);
    std::string mode = t["display_mode"].value_or(std::string(kModes[uint32_t(s.display_mode)]));
    for (uint32_t i = 0; i < 3; i++)
        if (mode == kModes[i]) s.display_mode = DisplayMode(i);
    s.width = t["width"].value_or(s.width);
    s.height = t["height"].value_or(s.height);
    s.render_percent = t["render_percent"].value_or(s.render_percent);
    s.fps_cap = t["fps_cap"].value_or(s.fps_cap);
    s.fps_counter = t["fps_counter"].value_or(s.fps_counter);
    s.colour_blind = std::min(t["colour_blind"].value_or(s.colour_blind), 3u);
    s.vsync = t["vsync"].value_or(s.vsync);
    s.hdr_output = t["hdr_output"].value_or(s.hdr_output);
    s.msaa = std::min(t["msaa"].value_or(s.msaa), 8u);
    s.aniso = t["anisotropic_filtering"].value_or(s.aniso);
    s.renderer = ParseRenderer(t, s.renderer);
    s.custom_textures = t["custom_textures"].value_or(s.custom_textures);
    s.dump_textures = t["dump_textures"].value_or(s.dump_textures);
    s.texture_dump_format = std::min(t["texture_dump_format"].value_or(s.texture_dump_format), 1u);
    s.async_shaders = t["async_shaders"].value_or(s.async_shaders);
    s.join_ip = t["join_ip"].value_or(s.join_ip);
    s.keyboard_mouse = t["keyboard_mouse"].value_or(s.keyboard_mouse);
    s.mouse_look = t["mouse_look"].value_or(s.mouse_look);
    s.mouse_sensitivity = std::clamp(t["mouse_sensitivity"].value_or(s.mouse_sensitivity), 1u, 100u);
    s.aspect_ratio = t["aspect_ratio"].value_or(s.aspect_ratio);
    s.acoustics = t["acoustics"].value_or(s.acoustics);
    s.acoustics_strength = std::min(t["acoustics_strength"].value_or(s.acoustics_strength), 100u);
    s.acoustics_headphones = t["acoustics_headphones"].value_or(s.acoustics_headphones);
    s.acoustics_paths = t["acoustics_paths"].value_or(s.acoustics_paths);
    s.acoustics_reverb = t["acoustics_reverb"].value_or(s.acoustics_reverb);
    s.acoustics_reverb_level = std::min(t["acoustics_reverb_level"].value_or(s.acoustics_reverb_level), 100u);
    s.acoustics_tails = std::min(t["acoustics_tails"].value_or(s.acoustics_tails), 100u);
    input::LoadControls(t["controls"].as_table());
    s.pause_on_focus_loss = t["pause_on_focus_loss"].value_or(s.pause_on_focus_loss);
    s.audio_output = std::min(t["audio_output"].value_or(s.audio_output), audio::kOutputMono);
    for (const Option& o : kGame.options) {
        if (o.flag) *o.flag = t[o.key].value_or(*o.flag);
        else *o.value = t[o.key].value_or(*o.value);
    }
    if (g_load_keys) g_load_keys(&t);
    if (kGame.load) kGame.load(&t);
    if (!GameKeepsPlayers()) LoadPlayers(t, s);
    audio::SetOutputMode(s.audio_output);
    ApplyAcoustics();
}

void ApplyAcoustics() {
    audio::acoustics::Configure(Get().acoustics, Get().acoustics_strength / 100.0f);
    audio::acoustics::SetHeadphones(Get().acoustics_headphones);
    audio::acoustics::SetPaths(Get().acoustics_paths);
    audio::acoustics::SetRoom(Get().acoustics_reverb, Get().acoustics_reverb_level / 100.0f);
    audio::acoustics::SetTails(Get().acoustics_tails / 100.0f);
}

namespace {

toml::table Table() {
    const Settings& s = Get();
    toml::table t{{"monitor", s.monitor},
                  {"display_mode", kModes[uint32_t(s.display_mode)]},
                  {"width", int64_t(s.width)},
                  {"height", int64_t(s.height)},
                  {"render_percent", int64_t(s.render_percent)},
                  {"fps_cap", int64_t(s.fps_cap)},
                  {"fps_counter", s.fps_counter},
                  {"colour_blind", int64_t(s.colour_blind)},
                  {"vsync", s.vsync},
                  {"hdr_output", s.hdr_output},
                  {"msaa", int64_t(s.msaa)},
                  {"anisotropic_filtering", int64_t(s.aniso)},
                  {"renderer", kRenderers[uint32_t(s.renderer)]},
                  {"custom_textures", s.custom_textures},
                  {"dump_textures", s.dump_textures},
                  {"texture_dump_format", int64_t(s.texture_dump_format)},
                  {"async_shaders", s.async_shaders},
                  {"join_ip", s.join_ip},
                  {"keyboard_mouse", s.keyboard_mouse},
                  {"mouse_look", s.mouse_look},
                  {"mouse_sensitivity", int64_t(s.mouse_sensitivity)},
                  {"aspect_ratio", s.aspect_ratio},
                  {"acoustics", s.acoustics},
                  {"acoustics_strength", int64_t(s.acoustics_strength)},
                  {"acoustics_headphones", s.acoustics_headphones},
                  {"acoustics_paths", s.acoustics_paths},
                  {"acoustics_reverb", s.acoustics_reverb},
                  {"acoustics_reverb_level", int64_t(s.acoustics_reverb_level)},
                  {"acoustics_tails", int64_t(s.acoustics_tails)},
                  {"pause_on_focus_loss", s.pause_on_focus_loss},
                  {"audio_output", int64_t(s.audio_output)}};
    if (!GameKeepsPlayers())
        for (int i = 0; i < kPorts; i++) t.insert(PlayerKey(i), PortName(s.players[i]));
    // a game setting under a runtime key is the one kept
    for (const Option& o : kGame.options) {
        if (o.flag) t.insert_or_assign(o.key, *o.flag);
        else t.insert_or_assign(o.key, int64_t(*o.value));
    }
    toml::table controls;
    input::SaveControls(&controls);
    t.insert_or_assign("controls", std::move(controls));
    toml::table game;
    if (kGame.save) kGame.save(&game);
    for (const auto& [key, value] : game) t.insert_or_assign(key, value);
    if (g_save_keys) g_save_keys(&t);
    return t;
}

}  // namespace

// written beside the real file and renamed over it, so a crash mid save keeps the old settings
void Save() {
    std::filesystem::path tmp = File();
    tmp += ".tmp";
    std::ofstream f(tmp);
    f << Table() << "\n";
    f.close();
    if (f) MoveFileExW(tmp.c_str(), File().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

void LogSettings() {
    std::ostringstream text;
    text << Table();
    std::istringstream lines(text.str());
    LOGR("Settings:");
    for (std::string line; std::getline(lines, line);)
        if (!line.empty()) LOGR("  %s", line.c_str());
}

Mode Desktop() {
    HMONITOR mon = MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm))
        return {dm.dmPelsWidth, dm.dmPelsHeight};
    return {uint32_t(GetSystemMetrics(SM_CXSCREEN)), uint32_t(GetSystemMetrics(SM_CYSCREEN))};
}

std::vector<Mode> DisplayModes() {
    HMONITOR mon = MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    std::vector<Mode> modes;
    if (!GetMonitorInfoW(mon, &mi)) return modes;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(mi.szDevice, i, &dm); i++) {
        // the desktop's colour depth; a monitor's portrait modes are the same modes turned
        if (dm.dmBitsPerPel != 32 || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480) continue;
        Mode m{dm.dmPelsWidth, dm.dmPelsHeight};
        if (std::none_of(modes.begin(), modes.end(), [&](const Mode& o) { return o.width == m.width && o.height == m.height; }))
            modes.push_back(m);
    }
    std::sort(modes.begin(), modes.end(), [](const Mode& a, const Mode& b) {
        return a.width != b.width ? a.width < b.width : a.height < b.height;
    });
    return modes;
}

namespace {

BOOL CALLBACK AddMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM list) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!GetMonitorInfoW(monitor, &mi)) return TRUE;
    bool saved = EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm) && dm.dmPelsWidth;
    // a monitor that was only just plugged in has no saved mode
    if (!saved && !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) return TRUE;
    Monitor m{{}, 0, {dm.dmPelsWidth, dm.dmPelsHeight}, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0};
    for (const wchar_t* c = mi.szDevice; *c; c++) m.device += char(*c);
    m.number = std::atoi(m.device.c_str() + m.device.find_last_not_of("0123456789") + 1);
    reinterpret_cast<std::vector<Monitor>*>(list)->push_back(m);
    return TRUE;
}

struct MonitorSearch {
    std::wstring device;
    HMONITOR found;
};

BOOL CALLBACK MatchMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    MonitorSearch& search = *reinterpret_cast<MonitorSearch*>(param);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi) || search.device != mi.szDevice) return TRUE;
    search.found = monitor;
    return FALSE;
}

}  // namespace

std::vector<Monitor> Monitors() {
    std::vector<Monitor> list;
    EnumDisplayMonitors(nullptr, nullptr, AddMonitor, LPARAM(&list));
    if (list.empty()) list.push_back({"", 1, Desktop(), true});
    std::sort(list.begin(), list.end(), [](const Monitor& a, const Monitor& b) { return a.number < b.number; });
    return list;
}

void* FindMonitor(const std::string& device) {
    MonitorSearch search{std::wstring(device.begin(), device.end()), nullptr};
    if (!device.empty()) EnumDisplayMonitors(nullptr, nullptr, MatchMonitor, LPARAM(&search));
    return search.found ? search.found : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

Mode Output() {
    const Settings& s = Get();
    if (s.width && s.height) return {s.width, s.height};
    return Desktop();
}

float PictureAspect() {
    if (!kGame.hor_plus) return Widescreen() ? 16.0f / 9 : 4.0f / 3;
    const std::string& a = Get().aspect_ratio;
    for (const Aspect& k : kAspects)
        if (a == k.name) return k.value;
    // "screen", or a shape this build does not know: the output's
    Mode m = CachedOutput();
    float v = m.height ? float(m.width) / float(m.height) : 16.0f / 9;
    return std::clamp(v, 4.0f / 3, 32.0f / 9);
}

float HorPlus() { return kGame.hor_plus ? PictureAspect() * 3 / 4 : 1.0f; }

// Output for every frame: the desktop mode lookup reads the registry, so it runs again only when the resolution
// setting or the window's monitor changes
Mode CachedOutput() {
    struct Key {
        uint32_t width;
        uint32_t height;
        HMONITOR monitor;
        bool operator==(const Key&) const = default;
    };
    static std::mutex lock;
    static Key key{};
    static Mode mode{};
    const Settings& s = Get();
    Key now{s.width, s.height, MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY)};
    std::lock_guard<std::mutex> guard(lock);
    if (!(now == key) || !mode.height) {
        key = now;
        mode = Output();
    }
    return mode;
}

static std::atomic<bool> g_size_at_start{false};
bool SizeAtStart() { return g_size_at_start; }
void SetSizeAtStart(bool at_start) { g_size_at_start = at_start; }

// asked per frame and per HUD quad: CachedOutput costs a monitor lookup, the registry only on a change
bool Widescreen() {
    Mode m = CachedOutput();
    return m.width * 2 >= m.height * 3;  // 3:2 or wider
}

float FrameAspect() {
    if (kGame.frame_aspect) return kGame.frame_aspect();
    return PictureAspect();
}

float RenderScale(uint32_t guest_height) {
    float h = CachedOutput().height * (Get().render_percent / 100.0f);
    return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
}

}  // namespace app
