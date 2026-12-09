#pragma once

#include <SDL.h>
#include <algorithm>
#include <cstdint>
#include <string>

namespace at1_host_input {
inline Sint16 virtual_trigger_axis(int value) {
    return static_cast<Sint16>(std::clamp<std::int64_t>(std::int64_t(value) * 2 - 32768, -32768, 32767));
}

inline SDL_Joystick *attach_virtual_pad(const char *name, void *owner, decltype(SDL_VirtualJoystickDesc::Rumble) rumble) {
    SDL_VirtualJoystickDesc desc{};
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = name;
    desc.userdata = owner;
    desc.Rumble = rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    if (device < 0) return nullptr;
    if (auto *joystick = SDL_JoystickOpen(device)) {
        SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
        SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
        return joystick;
    }
    const std::string error = SDL_GetError();
    SDL_JoystickDetachVirtual(device);
    SDL_SetError("%s", error.c_str());
    return nullptr;
}

inline void detach_virtual_pad(SDL_Joystick *&joystick) {
    if (!joystick) return;
    const auto id = SDL_JoystickInstanceID(joystick);
    SDL_JoystickClose(joystick);
    joystick = nullptr;
    for (int device = 0; device < SDL_NumJoysticks(); ++device) {
        if (SDL_JoystickGetDeviceInstanceID(device) != id) continue;
        SDL_JoystickDetachVirtual(device);
        return;
    }
}
}
