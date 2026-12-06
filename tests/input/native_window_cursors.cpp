// Exercise the SDL window's cursor owner with the delivered files and a damaged copy.
#include "at1_cursor.hpp"

#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
    if (argc != 3 || SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    {
        at1_host_input::Cursor cursor;
        assert(cursor.load(argv[1]));
        SDL_Event motion{};
        motion.type = SDL_MOUSEMOTION;
        motion.motion.windowID = 1;
        motion.motion.xrel = 1;
        cursor.event(motion, 1, true);
        std::array<SDL_Cursor *, 3> selected{};
        unsigned index = 0;
        for (const int size : {32, 48, 64}) {
            cursor.update_owned(true, true, size);
            auto *current = SDL_GetCursor();
            assert(current && current != SDL_GetDefaultCursor());
            selected[index++] = current;
        }
        assert(selected[0] != selected[1] && selected[1] != selected[2] && selected[0] != selected[2]);
        assert(!cursor.load(argv[2]));
        std::cout << SDL_GetError() << '\n';
        for (const int size : {32, 48, 64}) assert(!cursor.ready(size));
        assert(cursor.load(argv[1]));
    }
    SDL_Quit();
}
