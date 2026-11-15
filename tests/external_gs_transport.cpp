#include "external.hpp"
#include "ps2/os.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
int main(int argc, char **argv) {
    using namespace ps2::gs::external;
    const std::string mode = argc > 1 ? argv[1] : "ok";
    if (mode == "off") { assert(!selected()); std::puts("baseline selection PASS"); return 0; }
    assert(selected());
    if (mode == "headless") { reset(true); return 99; }
    const bool wide = mode == "wide";
    open(reinterpret_cast<void *>(1), 1920, 1080, 4, wide); // fake DLL only; creates NO HWND/device
    unsigned char unaligned[33]; std::memset(unaligned, 0xAB, sizeof unaligned);
    gif(2, unaligned + 1, 1); gif(1, unaligned + 1, 1); gif(2, unaligned + 1, 1);
    gif_soft_reset(1); gif_soft_reset(7);
    if (mode == "owner") { std::thread t([&] { read_fifo(unaligned + 1, 1); }); t.join(); return 99; }
    read_fifo(unaligned + 1, 2); assert(unaligned[1] == 1 && unaligned[32] == 32);
    read_fifo(unaligned + 1, 2); assert(unaligned[1] == 2 && unaligned[32] == 33);
    Pcsx2GsPrivRegs r{}; r.regset1[14] = 0x1234; r.siglblid = 0x9876; present(r);
    resize(0, 0); resize(3840, 2160);
    reset(false); reset(true);
    close(); std::puts("production Windows external GS transport PASS");
}
