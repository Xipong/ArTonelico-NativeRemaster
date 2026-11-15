// Execute the patched production keys.ini parser without a window/GPU.
#include "keymap.hpp"
#include <SDL.h>
#include <cassert>
#include <iostream>

// Only the name lookup symbol is needed for linking unrelated key-binding branches.
// Scale-only tests never use it; this is not a simulated SDL/window acceptance test.
extern "C" const char *SDLCALL SDL_GetScancodeName(SDL_Scancode) { return ""; }

int main() {
    for (int scale = 1; scale <= 6; ++scale) {
        keymap::Config config;
        std::vector<std::string> problems;
        const auto text = keymap::with_scale("# intact\nlook = sharp\nscale = 1\n", scale);
        keymap::parse(text, config, problems);
        assert(problems.empty());
        assert(config.scale == scale);
        assert(text.find("# intact\nlook = sharp\n") == 0);
    }
    for (const char *bad : {"0", "7", "-1", "4x", "999999999999999999999", ""}) {
        keymap::Config config;
        config.scale = 4;
        std::vector<std::string> problems;
        keymap::parse(std::string("scale = ") + bad + "\n", config, problems);
        assert(!problems.empty());
        assert(config.scale == 4); // invalid persisted value does not silently clamp
    }
    std::cout << "production keymap scale roundtrips PASS\n";
}
