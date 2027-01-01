#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace input {

// the console controller's report, analog buttons are 0-255
struct Pad {
    bool connected = false;
    uint16_t buttons = 0;  // dpad up/down/left/right, start, back, left thumb, right thumb
    uint8_t analog[8] = {};  // A B X Y black white left trigger right trigger
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

void Init();  // window thread, before boot; the game code window starts it earlier
bool AnyController();  // one is connected
bool PadConnected(int slot);  // controller slot 0-3
// as XINPUT_GAMEPAD masks, the left stick's up and down as the dpad's; triggers and GameInfo::pad left out
uint16_t HeldOnAnyController();
// the controller the settings put on that port, then GameInfo::pad
Pad Poll(int port);
uint16_t PolledButtons();  // for GameInfo::pad: Pad::buttons as the controller had them, before the game's keys
void Rumble(int port, uint16_t left, uint16_t right);

// keyboard and mouse: controller 1, beside any pad on that port, while the game window is in front (keyboard_mouse)
// the controls: the settings file's [controls] (toml::table, or null) over GameInfo::controls over the built-in keys
void LoadControls(const void* table);
void SaveControls(void* table);  // every control, as the settings file has them
// one control's keys and mouse buttons, for a game's own key bindings page (docs/controls.md, "A game's own page"). A
// source is a Windows virtual key, or kMouseSource and on: left, right, middle, x1, x2, wheel up, wheel down. Any thread
inline constexpr int kMouseSource = 0x100, kWheelSource = 0x105;
std::vector<int> Bindings(const char* control);
std::vector<int> DefaultBindings(const char* control);  // with nothing from the settings file
void SetBindings(const char* control, const std::vector<int>& sources);  // at once; app::Save keeps it
uint32_t ControlsVersion();                // goes up with each change, for text made from the bindings
std::string SourceLabel(int source);       // as the keyboard calls it, "Left Mouse", "Wheel Up"; "" for none
std::string SourceText(int source);        // as the settings file has it, "key:E"
int SourceOf(const std::string& text);     // the reverse, 0 when it names nothing
// "press a key": from Begin to End no key, mouse button or wheel reaches the controls or the pointer, and the first one
// pressed in the game's window is the capture's. What is down at the end stays off the controls until it is let go
void CaptureBegin();
int CaptureRead();  // the source pressed, 0 while there is none
void CaptureEnd();
bool Capturing();
// a menu is up: the keyboard has the game's default controls in place of the player's, so its keys move in the menus
// whatever they are bound to in play. A key held as this changes, and bound differently, is off until it is let go
void MenuControls(bool on);
// whether a key or mouse button is down, for a game that reads one itself: in front, and not taken by an overlay, the
// pointer or a capture. The wheel is never held
bool SourceHeld(int source);
// what the keyboard and mouse alone held at controller 1's last poll: GameInfo::pad tells a key from the pad's button
Pad KeyboardMouse();
// direct mouse aim: under mouse_look the game takes the mouse's movement itself, in counts, and the right stick gets
// none of it (a stick is a speed; a game that turns its camera by the counts aims as a PC game does)
void MouseDirect(bool on);
bool MouseTake(float* dx, float* dy);  // counts since the last take, right and down; false if nothing moved
// window thread, from the game window's messages
void Window(void* hwnd);  // the window is up: its mouse movement comes as WM_INPUT under mouse_look
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);  // true: handled

// the mouse as a pointer over the game's picture, for a game's own menus (docs/controls.md, "Pointer")
struct Pointer {
    bool inside = false;   // over the picture, the window in front and the pointer wanted
    bool shown = false;    // wanted, and the mouse used since a key or a pad was
    float x = 0, y = 0;    // across and down the picture, 0 to 1 inside it, past them in its bars
    float aspect = 4.0f / 3.0f;  // the picture's width over its height, as shown
    uint32_t moved = 0;    // counts the pointer's moves
    uint8_t held = 0;      // buttons: 1 left, 2 right, 4 middle, 8 x1, 16 x2
    uint32_t presses[5] = {};  // counts each button's presses, the order of held's bits
    int32_t wheel = 0;     // notches turned while wanted, up positive; a running total
};
Pointer GetPointer();  // any thread
// any thread: a menu wants the pointer, or no longer does. Each caller pairs its own calls, and the pointer is wanted
// while any caller wants it. While wanted, mouse_look lets the pointer go and the mouse's buttons and wheel are the
// pointer's, not the controls'; a button held when the want ends stays the pointer's until let go
void PointerWant(bool on);
enum class Device : uint8_t { pad, keyboard, mouse };
Device LastUsed();  // the last controller 1 used: a key, the mouse or a pad
// window thread: the cursor is to be hidden over the client area (mouse_look holds the mouse, or the pointer is wanted
// and a key or pad was used since the mouse moved). The window's WM_SETCURSOR asks this before ImGui, which would
// otherwise show its arrow there whatever the game is doing
bool CursorHidden();
// any thread: an overlay draws a cursor of its own and sets the system one itself (RTX Remix's menu hides it each
// frame): while on, the SDK leaves the cursor alone. Pair it with PointerWant, which takes the mouse from the game
void CursorElsewhere(bool on);
// any thread: an overlay takes the keyboard (a text box in RTX Remix's menu): keys press no control while on, and a key
// held when it ends stays the overlay's until let go
void KeysElsewhere(bool on);
std::string KeyName(int vk);  // a Windows virtual key as the keyboard calls it ("Enter", "Esc"), "" for none
std::string ControlName(const char* control);  // the first key or mouse button bound to a control, "" for none

}  // namespace input
