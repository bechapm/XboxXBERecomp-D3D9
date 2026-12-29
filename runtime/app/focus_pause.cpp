// Pause on focus loss: the title's thread waits while the window is in the background or minimized, its sound and
// clocks stopped with it
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdlib>

#include "app/app.h"
#include "audio/audio.h"
#include "kernel/kernel.h"

namespace xnet {
bool InSession();  // xdk/xnet.cpp
}  // namespace xnet

namespace app {

namespace {

constexpr DWORD kPollMs = 20;

bool ShouldPause() {
    // the other consoles in a network game would time out
    if (!Get().pause_on_focus_loss || xnet::InSession()) return false;
    // a test run never has the focus
    static const bool background = std::getenv("XBE_BACKGROUND") != nullptr;
    if (background) return false;
    // a window still hidden is opened by this same thread
    HWND hwnd = static_cast<HWND>(Window());
    if (!hwnd || !IsWindowVisible(hwnd)) return false;
    if (IsIconic(hwnd)) return true;
    HWND front = GetForegroundWindow();
    if (front == hwnd) return false;
    // a window of this process in front is the game's own or a tool's drawn over it (a hooked Direct3D 9's menu)
    DWORD owner = 0;
    GetWindowThreadProcessId(front, &owner);
    return owner != GetCurrentProcessId();
}

}  // namespace

void WaitForFocus() {
    if (!ShouldPause()) return;
    audio::SetPaused(true);
    kernel::HoldGuestTime(true);
    while (ShouldPause()) Sleep(kPollMs);
    kernel::HoldGuestTime(false);
    audio::SetPaused(false);
}

}  // namespace app
