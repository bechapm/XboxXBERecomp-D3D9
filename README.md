# Xbox XBE Recomp

A tool for creating unofficial native PC ports of original Xbox games. Games are statically recompiled from their x86 XBE into native 64 bit Windows executables. The game's x86 code is translated to C++ ahead of time. The Xbox kernel and the XDK libraries (Direct3D 8, DirectSound, XAPI, XNet) are implemented at the API level on Windows. Everything is drawn with a native Direct3D 12 renderer and played through XAudio2.

This tool was originally created for porting [Tom Clancy's Splinter Cell: Double Agent](https://github.com/TGP482/SCDoubleAgent-XBERecomp) and was later used to port:
- [BLACK](https://github.com/TGP482/BLACK-XBERecomp)
- [007: From Russia With Love](https://github.com/TGP482/007FRWL-XBERecomp)
- [007: Nightfire](https://github.com/TGP482/007Nightfire-XBERecomp)

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation

- Put this repository in your game repository as `sdk/`. This can be a copy or a submodule.
- In the game's `CMakeLists.txt`:
   ```cmake
   include(sdk/cmake/XbeRecomp.cmake)
   file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
   list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
   add_xbe_image(MyGame default.xbe game.toml 128 game)
   ```
- Build with Clang and Ninja (`clang++`, `-fuse-ld=lld`). Zydis, toml++, Dear ImGui and SDL3 are fetched by CMake.

## Game Setup

1. Copy `templates/game` to a new repository and put this SDK in it as `sdk/`. Set `GAME_TITLE`, `GAME_XBE` and `GAME_EXE` at the top of `build.bat` (`GAME_EXE` in `release.bat` too), and the target and xbe in `add_xbe_image` in `CMakeLists.txt`.
2. Put the game's XBE and its data folders in the `assets` folder. No game files, keys or generated code belong in any repository.
3. Run `xbe_symbols`, which `build.bat` does on the first build:
   ```
   xbe_symbols assets\default.xbe sdk\xdk --library MyGame.dll --out config\game.toml
   ```
   This prints the XBE's library versions, picks `xdk/<build>/signatures.toml` and finds the XDK functions and data the host replaces, then writes the config: `[xbe]` with a partition count and the code sections, the `layout.toml` include, `[symbols]` and `[data]`. Misses and ambiguous names are listed and left at 0, which become trapping stubs. It stops when no `signatures.toml` exists for the XBE's build.
4. Fill in `app::kGame` in `src/common/game_info.cpp`: title, window name, log and settings file names, splash, the xbe to exe table, game options, and the hooks for loading, the window, drawing and the pads.
5. Game hooks go in `src/game`. Define `X86_FUNC(sub_XXXXXXXX)` to replace a recompiled function, and call `__imp__sub_XXXXXXXX` to reach the original. `python sdk/tools/symbols/xbe2pe.py config/game.toml game.exe` writes a flat PE with the recompiled functions as exports for Ghidra.
6. Run `build.bat`. One game repo can build several images, one config and `add_xbe_image` each; `--name` sets the config's `generated/<name>`, which is the folder argument of `add_xbe_image`.

A new XDK build needs `xdk/<build>/layout.toml` and signatures made from titles whose configs are complete: `xbe_symbols --sign config/a.toml [config/b.toml] --out sdk/xdk/<build>/signatures.toml`. Signatures are lengths and hashes of the functions with addresses masked, never library code.

## Features

### Recompiler
- **Function Discovery** - Finds every function in the XBE by following direct calls, code pointers and the gaps between known functions.
- **Jump Tables** - Resolves switch tables of every form the Xbox compiler writes, including byte indexed and backwards tables, memcpy tables and copy sleds.
- **C++ Exceptions** - Supports C++ exceptions, with try and catch blocks working as on the Xbox.
- **x87, SSE and MMX** - Translates x87, SSE and MMX instructions, with the x87 register stack tracked at run time.
- **Overridable Functions** - Makes every recompiled function replaceable, allowing a game to override any of them without editing generated code.
- **Instruction Hooks** - Adds `[[hook]]`, which calls a game function before or after any instruction, and can return from or jump within the function.
- **Analysis Overrides** - Adds `[[function]]`, `[[switch]]` and `[xbe] data_ranges` to add functions, set switch targets and mark data the analysis gets wrong.
- **Incremental Builds** - Only rewrites generated files when their content changes, keeping rebuilds fast.
- **Game Code on the Player's PC** - Builds the recompiled code into `<exe>.dll` on the first start of a release, from the player's own XBE, with the bundled recompiler, Clang and LLD behind a progress window. A release ships no game code.
- **XDK Signatures** - Finds the XDK functions and data in a new game automatically and writes its config.
- **LTCG Libraries** - Supports games built with link time code generation, where library functions take their arguments in registers.

### CPU and Kernel
- **Guest Calls** - Adds indirect calls and host calls into game code, with the Xbox's 733 MHz timer and Pentium III CPUID.
- **x87 Precision** - Follows the game's x87 precision setting, giving the same results as on the Xbox.
- **CRT Math** - Computes the game's math functions on the host, fixing math that returned invalid results at random.
- **Kernel** - Implements threads, waits, files, memory, crypto and EEPROM settings, with game files read from host folders or a disc image.
- **Image Switching** - Relaunches into the matching executable when the game loads another XBE, keeping the window on screen without a gap.

### Graphics
- **Direct3D 8** - Implements Direct3D 8 as the XDK does it, including immediate mode draws, palettes, gamma ramps and Direct3D code built into the game.
- **Native Direct3D 12 Renderer** - Translates the Xbox's vertex programs, pixel combiners and fixed function pipeline to HLSL, with rendering on its own thread.
- **Native Direct3D 9 Renderer** - Draws with Direct3D 9 instead when `renderer = "d3d9"` is in the settings file, using its fixed function pipeline wherever it matches the Xbox, for tools that hook Direct3D 9 such as RTX Remix. See [docs/d3d9.md](docs/d3d9.md).
- **Any Picture Shape** - Shows a game that widens its own camera at any shape from 4:3 to 32:9 (`aspect_ratio` in the settings file), with its 2D placed by anchors the game names, as in a modern UI layout. See [docs/widescreen.md](docs/widescreen.md).
- **Host Code in Game Tables** - Gives host functions guest addresses (`dispatch::HostThunk`, `runtime/cpu/dispatch.h`), so a game's own function tables, callbacks and menu classes can hold host code.
- **Renderer Extensions** - Allows a game to change render targets, add passes and add to the generated shaders through `gpu::Extension`, set with `gpu::SetExtension` from `GameInfo::init`.

### Audio
- **DirectSound** - Mixes sound in software through XAudio2, with Xbox ADPCM, streams, mix bins and the effects image.
- **Sound Through Walls** - A game can hand over its level's surfaces and what each is made of (`runtime/audio/acoustics.h`), and every 3D sound is then muffled by what lies between it and the listener, by band, as much as each material lets through. The rays are Steam Audio's, loaded from `phonon.dll` beside the exe when present; `acoustics` and `acoustics_strength` in the settings file, `XBE_ACOUSTICS=0` or `1` to override (`XBE_ACOUSTICS_ALTERNATE=<seconds>` switches it on and off that often, to hear it in one run), `XBE_ACOUSTICS_LOG=1` (or a number of milliseconds) to log the listener, the sounds' positions and those behind walls. A game whose sound positions follow its camera says where they are in the level each frame (`SetSoundSpace`). A sound the walls block is also heard by its way round them, from the doorway or the corner it reaches the listener by, as quiet as that way is long (Steam Audio's baked paths, worked out in a few seconds after each level is handed over; `acoustics_paths`, `XBE_ACOUSTICS_PATHS=0` or `1`), and, with or without those, round the nearest edges of the walls themselves and off the surfaces it shares with the listener, so a sound a step behind a corner is dulled and not gone (`runtime/audio/bends.h`). Every 3D sound is also answered by the room round the listener, its echoes and reverberation traced from the level's surfaces ten times a second, in place of the title's own reverb (`acoustics_reverb`, `acoustics_reverb_level`, `XBE_ACOUSTICS_REVERB=0` or `1`). With `acoustics_headphones` (`XBE_HEADPHONES=0` or `1`) every mono 3D sound's two ears come from Steam Audio's head filter, so a sound is heard above, below and behind as well as left and right.

### Input
- **Controller** - Supports Xbox, PlayStation and Switch controllers through SDL3, with hot plugging and rumble.
- **Keyboard and Mouse** - Plays as controller 1 beside any pad, with keys and mouse buttons bound in the settings file and the mouse on the right stick. See [docs/controls.md](docs/controls.md).

### General
- **Disc Images** - Runs the game from an ISO in the `assets` folder, either a whole disc dump or the game partition, or from the extracted data files.
- **System Link** - System Link can be played over LAN, or by directly connecting to a friend's IP address.
- **Bink Movies** - Fixes Bink movies playing too fast above 30 FPS and crashing on fast reads, for games that use Bink.
- **Mods** - Loads libraries from a `mods` folder beside the exe, with hooks into each frame and, under Direct3D 9, each draw. See [docs/mods.md](docs/mods.md).
- **Crash Dumps** - Writes crash dumps to a `CrashDumps` folder beside the exe.

### Miscellaneous
- **Boot Splash** - Place a `splash.png` (or `.bmp`) beside the exe to display a splash screen at launch.
- **Diagnostics** - Logs frame timing with `XBE_PERF`, captures a frame with F3 when `XBE_CAPTURE_DIR` is set, enables the Direct3D 12 debug layer with `XBE_D3D12_DEBUG` and silences the sound for test runs with `XBE_MUTE` (and writes what would have been heard to a WAV file with `XBE_AUDIO_CAPTURE`), keeps a test run off screen and out of the focus with `XBE_BACKGROUND` (on a chosen monitor with `XBE_MONITOR`, by device name or number), and drives test runs with `XBE_PAD_SCRIPT` and `XBE_TEST_DIR` (scripted or file-fed presses, frames saved on request; `runtime/core/testdrive.h`).
- **Headless Harness** - Builds and runs a game on Linux without a window, GPU, audio or controller, for testing.
- **SDK Sync** - Keeps the `sdk/` copies in game repositories in step with this repository.

## Credits

- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks this follows.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay and [SDL](https://github.com/libsdl-org/SDL) for the window, input and controllers, and [Steam Audio](https://github.com/ValveSoftware/steam-audio) for sound through walls.
- [xemu](https://github.com/xemu-project/xemu) and [Cxbx-Reloaded](https://github.com/Cxbx-Reloaded/Cxbx-Reloaded) as references for the Xbox's hardware and API behaviour. This project does not use emulation or any emulator code.
