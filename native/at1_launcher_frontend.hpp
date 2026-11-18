#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <string>

namespace port {
using W = std::wstring;
using Settings = std::map<W, W>;
struct DesktopDisplay {
    int width = 1920, height = 1080;
    bool fullscreen = false, steam_deck = false;
};
DesktopDisplay desktop_display();

struct FrontendServices {
    // Return effective values through the same planner as the actual child.
    std::function<Settings(const Settings &)> effective;
    std::function<void(const Settings &)> save;
    std::function<DWORD(const Settings &)> play;
};
// A real Win32 window and native controls; never used by headless CLI calls.
DWORD frontend(Settings initial, const FrontendServices &services);
}
