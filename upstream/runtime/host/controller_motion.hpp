#pragma once

#include <SDL.h>
#include <array>

namespace at1_host_input {

// Each consumer observes its own admitted events. A menu can consume a
// deflection after the cursor sees it but before it reaches button prompts.
class ControllerMotion {
public:
    bool activated(const SDL_Event &event, SDL_JoystickID port0) {
        if (port0 < 0 || event.type != SDL_CONTROLLERAXISMOTION || event.caxis.which != port0)
            return false;
        const auto axis = event.caxis.axis;
        if (axis >= SDL_CONTROLLER_AXIS_MAX) return false;

        if (pad_ != port0) {
            sides_ = {};
            pad_ = port0;
        }
        // Only a new deflection or reversal counts. Triggers are one-sided.
        const int value = event.caxis.value;
        int &previous = sides_[axis];
        if (value > -8000 && value < 8000) previous = 0;
        const int side = value > 16000 ? 1 :
                         (axis < SDL_CONTROLLER_AXIS_TRIGGERLEFT && value < -16000 ? -1 : 0);
        if (!side || side == previous) return false;
        previous = side;
        return true;
    }

    void reset() { pad_ = -1; }

private:
    SDL_JoystickID pad_{-1};
    std::array<int, SDL_CONTROLLER_AXIS_MAX> sides_{};
};

} // namespace at1_host_input
