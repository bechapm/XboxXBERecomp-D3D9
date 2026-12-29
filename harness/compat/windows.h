#pragma once
// harness only: the Win32 names portable runtime and game files touch
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>

typedef long HRESULT;
typedef void* HANDLE;
typedef void* HMODULE;
typedef void* HWND;
typedef void* HCURSOR;
typedef const wchar_t* PCWSTR;
typedef unsigned int UINT;
typedef int BOOL;
#define WINAPI
#ifndef TRUE
#define TRUE 1
#endif

inline HMODULE GetModuleHandleW(const wchar_t*) { return nullptr; }
inline void* GetProcAddress(HMODULE, const char*) { return nullptr; }
inline HANDLE GetCurrentThread() { return nullptr; }

// window messages and keys a game's GameInfo::message names; no window sends them here
enum : uint32_t {
    WM_ACTIVATE = 0x0006, WM_SETCURSOR = 0x0020, WM_INPUT = 0x00FF, WM_KEYDOWN = 0x0100, WM_SYSKEYDOWN = 0x0104,
    WM_LBUTTONUP = 0x0202,
};
enum { WA_INACTIVE = 0, HTCLIENT = 1 };
enum { VK_BACK = 0x08, VK_RETURN = 0x0D, VK_ESCAPE = 0x1B, VK_SPACE = 0x20, VK_F1 = 0x70, VK_F3 = 0x72, VK_F10 = 0x79, VK_OEM_3 = 0xC0 };
#define LOWORD(v) ((uint16_t)((uintptr_t)(v) & 0xFFFF))
#define MAKEINTRESOURCEW(i) ((const wchar_t*)(uintptr_t)(uint16_t)(i))
inline HCURSOR LoadCursorW(void*, const wchar_t*) { return nullptr; }
inline HCURSOR SetCursor(HCURSOR) { return nullptr; }
inline short GetAsyncKeyState(int) { return 0; }
inline HWND GetForegroundWindow() { return nullptr; }
// no desktop to show a message on: the text goes nowhere, the caller logs it as well
enum : UINT { MB_ICONERROR = 0x10, MB_TOPMOST = 0x40000 };
inline int MessageBoxW(HWND, const wchar_t*, const wchar_t*, UINT) { return 1; }

struct SYSTEMTIME {
    uint16_t wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
};
inline void GetLocalTime(SYSTEMTIME* t) {
    std::time_t now = std::time(nullptr);
    std::tm l{};
    localtime_r(&now, &l);
    *t = {uint16_t(l.tm_year + 1900), uint16_t(l.tm_mon + 1), uint16_t(l.tm_wday), uint16_t(l.tm_mday),
          uint16_t(l.tm_hour), uint16_t(l.tm_min), uint16_t(l.tm_sec), 0};
}
// a path's own characters are narrow here, and so is the mode
inline std::FILE* _wfopen(const char* path, const wchar_t* mode) {
    return std::fopen(path, std::filesystem::path(mode).string().c_str());
}
inline uint64_t GetTickCount64() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
