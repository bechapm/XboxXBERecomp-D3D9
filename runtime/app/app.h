#pragma once
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "app/game_info.h"

// the host side: window, settings
namespace app {

enum class DisplayMode : uint32_t { Fullscreen, Borderless, Windowed };
inline constexpr uint32_t kFpsCapRefresh = 1;  // fps_cap: the monitor's refresh rate

// what draws the frame. Direct3D 9 is for tools that hook it (docs/d3d9.md): it is chosen when the game starts, never
// swapped in or out while it runs
enum class Renderer : uint32_t { D3D11, D3D12, Vulkan, D3D9 };
inline const char* RendererName(Renderer r) {
    if (r == Renderer::D3D9) return "Direct3D 9";
    if (r == Renderer::D3D11) return "Direct3D 11";
    return r == Renderer::Vulkan ? "Vulkan" : "Direct3D 12";
}
Renderer DefaultRenderer();  // Vulkan on Wine and Proton, Direct3D 12 where it runs, else Direct3D 11

struct Settings {
    // what a player's controller port has plugged in: the keyboard and mouse, a controller, or both
    struct Port {
        bool keyboard = false;
        int pad = -1;  // controller slot 0-3, -1 for none
    };
    static constexpr int kPorts = 4;

    std::string monitor;  // a Monitor::device, empty for the primary
    DisplayMode display_mode = DisplayMode::Borderless;
    uint32_t width = 0, height = 0;  // 0 is the desktop mode
    uint32_t render_percent = 100;   // of the output height
    uint32_t fps_cap = 60;           // 0 unlimited, kFpsCapRefresh the monitor's refresh rate
    bool fps_counter = false;        // drawn by the F10 panel, games with their own menu draw theirs
    uint32_t colour_blind = 0;       // 0 off, 1 protanopia, 2 deuteranopia, 3 tritanopia
    bool vsync = true;
    bool hdr_output = true;          // HDR10 on a display with Windows HDR on
    uint32_t msaa = 0;               // samples a pixel, 0 off
    uint32_t aniso = 0;              // 0 off
    Renderer renderer = DefaultRenderer();  // one that fails to start, or loses the GPU, gives way to the others
    bool custom_textures = true;     // images in textures\replacement\ beside the exe replace the game's
    bool dump_textures = false;      // each texture once into textures\dumps\ beside the exe
    uint32_t texture_dump_format = 0;  // 0 PNG, 1 DDS
    bool async_shaders = true;         // draws wait for new shaders off the render thread, settings file only
    // the game and its sound stop while the window is in the background; off unless the settings file asks
    bool pause_on_focus_loss = false;
    uint32_t audio_output = 0;         // audio::kOutputAuto, Stereo, Surround or Mono
    Port players[kPorts] = {{true, 0}, {false, 1}, {false, 2}, {false, 3}};  // guest ports 0 to 3
    std::string join_ip;                   // co-op: a host past the LAN the system link search also asks
    bool keyboard_mouse = true;      // controller 1 is the keyboard and mouse too, bound in [controls]
    bool mouse_look = false;         // the mouse turns controller 1's right stick; GameInfo::mouse_look by default
    uint32_t mouse_sensitivity = 80;  // 1 to 100
    // the picture's shape for a game that widens its own view (GameInfo::hor_plus): "screen" the output's, or one of
    // kAspects; another game is shown at its console's 4:3 or 16:9 whatever this says
    std::string aspect_ratio = "screen";
    // sound through the level (audio/acoustics.h), for a game that hands over its level: 3D sounds muffled by what lies
    // between them and the listener, by material, as much as acoustics_strength says (0 to 100)
    bool acoustics = false;
    uint32_t acoustics_strength = 100;
    // headphones: 3D sounds placed all round the listener, above and behind too, by a head's filter (audio/acoustics.h)
    bool acoustics_headphones = false;
    // with acoustics: a sound the walls block is also heard off the level's surfaces, bounce after bounce
    bool acoustics_paths = true;
    // with acoustics: 3D sounds are answered by the room round the listener, its echoes and reverberation traced from
    // the level's own surfaces, and how much of that is heard, 0 to 100
    bool acoustics_reverb = true;
    uint32_t acoustics_reverb_level = 50;
    // with the room: how much of the echo recorded into a sound itself is kept, 0 to 100 (100 is the sound as recorded)
    uint32_t acoustics_tails = 50;
};
// the shapes aspect_ratio takes besides "screen", width over height
struct Aspect {
    const char* name;
    float value;
};
inline constexpr Aspect kAspects[] = {{"4:3", 4.0f / 3}, {"16:10", 16.0f / 10}, {"16:9", 16.0f / 9}, {"21:9", 64.0f / 27},
                                      {"32:9", 32.0f / 9}};

Settings& Get();
void Load();
void ApplyAcoustics();  // acoustics and acoustics_strength to the mixer, after a change
void Save();
// set by core/keys.cpp when the game links it: the settings file's toml::table
inline void (*g_load_keys)(const void* table) = nullptr;
inline void (*g_save_keys)(void* table) = nullptr;
bool GameKeepsPlayers();  // GameInfo::save writes player1 itself: the runtime then leaves the ports alone
int KeyboardPort();       // the port the settings give the keyboard and mouse, -1 for none
void LogSettings();  // every setting, as the settings file has them
void LogSystem();    // the machine and the settings, at a run's start
void ApplyDisplay();  // any thread
struct Mode {
    uint32_t width, height;
};
Mode Desktop();
std::vector<Mode> DisplayModes();  // the game window's monitor's modes, width then height ascending, no repeats
Mode Output();
Mode CachedOutput();  // Output, cheap enough to ask every frame
struct Monitor {
    std::string device;  // \\.\DISPLAY1
    int number;          // Windows' own number for it
    Mode desktop;
    bool primary;
};
std::vector<Monitor> Monitors();               // the connected ones in number order, never empty
void* FindMonitor(const std::string& device);  // HMONITOR, the primary for empty or an unplugged one
float RenderScale(uint32_t guest_height);
// the renderer keeps the picture's size from the start until the next: a tool's d3d9.dll draws (RTX Remix), which takes
// the screen by the back buffer's size. A settings page says so beside what changes it (render scale, resolution, shape)
bool SizeAtStart();
void SetSizeAtStart(bool at_start);
// the output is 3:2 or wider: the console reports a widescreen TV and the frame is shown 16:9, else 4:3 as on a 4:3 TV
bool Widescreen();
// the shape the frame is shown at, width over height: a game that widens its own view (GameInfo::hor_plus) is shown at
// the aspect_ratio setting, at least 4:3 and at most 32:9; any other at 16:9 when Widescreen, else 4:3. Any thread
float PictureAspect();
// how many times wider than the console's 4:3 the picture is for a game that widens its own view, 1 for any other: the
// game widens its camera by it, and its 2D laid out for 4:3 is placed across it (gpu/picture.h)
float HorPlus();
// the title's thread, once per presented frame: the shape it is shown at, GameInfo::frame_aspect, else PictureAspect
float FrameAspect();

std::filesystem::path ExeDir();
// the game in assets (game_files.cpp): its folder and this executable's xbe, from the extracted files or a disc
// image (.iso), which it mounts as D:; false after telling the player what is missing
struct GameFiles {
    std::filesystem::path dir;
    std::vector<uint8_t> xbe;
};
bool FindGame(GameFiles& game);
std::string Sha1(const std::vector<uint8_t>& data);  // lower case hex
// the recompiled code, <exe>.dll, built from the game in assets when missing or out of date (game_code.cpp) and
// loaded; false after telling the player why the game cannot start, or when they chose not to start it yet
bool PrepareGameCode(const GameFiles& game);
int Instance();  // --instance N on the command line, 0 without: a second copy on this PC for system link tests
void* Window();  // HWND
// boot splash: GameInfo::splash .bmp or .png beside the exe, up before the game window
bool OpenSplash();        // window thread, at launch; false without one, and the game window opens at once
void SplashFirstFrame();  // the game's first Swap: waits out the splash's minimum, then opens the game window
void CloseSplash();       // window thread
void OpenGameWindow(bool apply = true);  // any thread but the window thread's; returns once the window is up
// relaunched: the previous instance keeps its window up until this one has shown its first frames (handover.cpp)
bool StartHandover();   // window thread, at launch; true: the game window starts hidden
bool HandingOver();
void FinishHandover();  // any thread but the window thread's: opens the game window, lets the old instance go

// ui_font.cpp: the game's own .ttf for ImGui, sized for the screen. At boot, before a renderer takes ImGui's texture;
// none keeps ImGui's
void LoadUiFont(std::vector<uint8_t> ttf);
void LoadUiFont(PictureFont font);
float PanelTextPixels(float screen_height);

// held around ImGui: the window thread's messages and the renderer's frame
std::recursive_mutex& UiLock();

// sleeps out the rest of the frame for the fps cap; the rate the title asks Direct3D for, 0 when not known
void Pace(uint32_t title_rate = 0);
void WaitForFocus();  // the title's thread, before a present: pause_on_focus_loss

}  // namespace app
