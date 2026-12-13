#pragma once

namespace at1::input {
// New connections, focus recovery and binding capture require a neutral
// physical sample before fresh input can reach the game.
class PortGate {
public:
    bool blocked() const noexcept { return blocked_; }
    void suspend() noexcept { blocked_ = true; }
    bool deliver(bool game_allowed, bool controls_neutral) noexcept {
        if (!game_allowed) { suspend(); return false; }
        if (!blocked_) return true;
        if (controls_neutral) blocked_ = false;
        return false;
    }
private:
    bool blocked_{};
};
}
