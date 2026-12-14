#include "input/field_cpu.hpp"
#include <cstring>

void game_service(ps2::Cpu&, unsigned, unsigned);
#include "stock/fixture.hpp"
#include "installed/fixture.hpp"

namespace {
using namespace ps2;
using ee_fixture::check;
constexpr unsigned History = 0xd05fc8, Party = 0xd04390, Talks = 0xd054c0;
constexpr unsigned Stack = 0x1850000, Return = 0x101010, Global = 0xa7ea70, Card = 0x1a00000;
constexpr unsigned Dive = 0x1978c0, Node = 0x197898, Menu = 0x1500000, Special = 0xd05cb0;
constexpr unsigned Inventory = 0xd26fb0, Ocarina = Inventory + 3 * 110, Recipe = Inventory + 3 * 581;
auto execute = installed_raw::execute;

Cpu start() {
    Cpu c{};
    set32(c.r[28], Global);
    set32(c.r[29], Stack);
    set32(c.r[31], Return);
    c.budget = 10000000;
    return c;
}

int run(unsigned pc, unsigned a = 0, unsigned b = 0, unsigned talk = 0, unsigned event = 0) {
    auto c = start();
    set32(c.r[4], a);
    set32(c.r[5], b);
    set32(c.r[6], talk);
    set32(c.r[7], event);
    execute(c, pc, 0);
    check(c.pc == Return && c.r[29].w[0] == Stack, "unbalanced retail call");
    return c.r[2].sw[0];
}

void record(unsigned scene) {
    auto c = start();
    set32(c.r[17], scene);
    execute(c, 0x19615c, 0);
    check(c.pc == 0x19840c && ld8(History + 8 * scene), "event not recorded");
}

void save_and_reload() {
    unsigned size = 0;
    for (unsigned i = 0; i < 38; ++i) size += ld32(0x58ed58 + i * 12 + 4);
    st32(Global - 30744, size);
    check(run(0x13b494) == Card, "save writer");
    std::memset(g_ram + History, 0, 8 * 976);
    std::memset(g_ram + Inventory, 0, 3 * 925);
    std::memset(g_ram + Special, 0, 8 * 93);
    check(run(0x13b708, Card, size) == 0, "save checksum");
}

void inventory_effect(unsigned scene) {
    // Inventory commands from block 1 of the three scripts, checked against EVD.
    if (scene == 973) run(0x31aba0, 581, 1);
    if (scene == 974 || scene == 975) {
        check(ld8(Ocarina) == 1, "handover without the item");
        run(0x31aba0, 110, -1);
    }
}

int rest() {
    run(0x326da0);
    int id = run(0x2ee268, 2);
    if (id < 0) return -1;
    unsigned row = 0x7359b0 + 22 * id;
    run(0x2ee478, 2, id, ld16(row + 2), ld16(row + 4));
    const unsigned scene = ld16(row + 4);
    check(ld8(History + 8 * scene), "rest did not launch the topic");
    inventory_effect(scene);
    return scene;
}

void draw_recipe() {
    // Pack 187 in field 35. With the ELF's initial RNG seed, the fourth
    // opening offers the recipe for item 110 as the first of five cards.
    const auto pack = ld16(ld32(ld32(0x836a2c) + 52 + 36));
    check(pack == 187, "card pack");
    st64(ld32(0x8fb7f8) + 168, 1);
    for (int i = 0; i < 4; ++i) check(run(0x18446c, pack, Menu) == 5, "pack contents");
    check(ld16(Menu) == 581, "Ocarina recipe in pack");
    run(0x31aba0, ld16(Menu), 1);
    check(ld8(Recipe) == 1 && run(0x18a94c, 110) == 2, "card unlocked the recipe");
}

int craft() {
    // Original first-craft handler after accepting one Ocarina in the menu.
    auto c = start();
    set32(c.r[20], Menu);
    set32(c.r[17], Menu + 0x28000);
    st16(Menu + 0x28000 + 28810, 110);
    st16(Menu + 0x28000 + 29984, 0xffff);
    st16(Menu + 59328 + 156, 1);
    execute(c, 0x3151e0, 0);
    check(c.pc == 0x31ffe8 && ld8(Ocarina) == 1, "Ocarina crafted");
    int scene = std::int16_t(ld16(Menu + 0x28000 + 29984));
    if (scene >= 0) {
        record(scene);
        inventory_effect(scene);
    }
    return scene;
}

enum class Timing { BeforeDive, BeforeRest, AfterRequest, MishaAway };

void route(Timing timing, bool remaster) {
    execute = remaster ? installed::execute : installed_raw::execute;
    std::memset(g_ram + History, 0, 8 * 976);
    std::memset(g_ram + Inventory, 0, 3 * 925);
    std::memset(g_ram + 0xd04d98, 0, 925);
    // Isolate Misha's two Ocarina topics from unrelated conversations.
    for (int i = 0; i < 254; ++i) st8(Talks + 8 * i, 3);
    for (int i = 0; i < 93; ++i) st8(Special + 8 * i, i == 58 || i == 59 ? 0 : 3);
    st16(Party, 0);
    st16(Party + 2, 1);
    st16(Party + 4, 2);
    st16(Party + 32, 3);
    run(0x197a78);
    const bool early = timing == Timing::BeforeDive || timing == Timing::BeforeRest;
    if (early) draw_recipe();
    if (timing == Timing::BeforeDive) {
        check(craft() == (remaster ? -1 : 974), "craft before the ninth level");
        save_and_reload();
        check(rest() == -1 && ld8(Ocarina) == remaster, "no early rest handover");
    }
    for (unsigned scene : {587, 594, 602, 609, 621, 633, 644, 655, 660, 667}) record(scene);
    check(run(Node, 126) == 668, "Cosmosphere request");
    if (timing == Timing::BeforeRest)
        check(craft() == (remaster ? -1 : 974), "craft before speaking with Misha");
    check(rest() == 973 && ld8(Recipe) == 1 + early, "Misha's recipe conversation");
    if (!early) {
        if (timing == Timing::MishaAway) st16(Party + 4, 3);
        check(craft() == (timing == Timing::MishaAway ? -1 : 974), "normal first craft");
        st16(Party + 4, 2);
    }
    save_and_reload();
    const bool later = (early && remaster) || timing == Timing::MishaAway;
    if (later) check(run(Dive, 2) == -1 && rest() == 975, "handover after the request");
    save_and_reload();
    check(!ld8(Ocarina) && ld8(History + 8 * 974) == !later && ld8(History + 8 * 975) == later,
          "one handover consumed one Ocarina");
    check(rest() == -1 && run(0x1974e0, 110) == -1, "no repeated handover");
    check(run(Dive, 2) == 670 && run(Node, 126) == 671, "Misha's next Dive and finale");
}
}

void game_service(ps2::Cpu& c, unsigned pc, unsigned) {
    using namespace ps2;
    switch (pc) {
    case 0x196030: record(c.r[4].w[0]); break;
    case 0x19840c: case 0x31ffe8: return; // Notification and craft result UI.
    case 0x2d81e4: case 0x2e03e8: case 0x2ef05c: case 0x325e14: break; // Item names and dialogue UI.
    case 0x100388: set32(c.r[2], Card); break;
    case 0x143538: break;
    case 0x3d5b7c: std::memset(g_ram + c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]); break;
    default: throw std::runtime_error("unexpected game service " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}

int main(int argc, char** argv) {
    check(argc == 2, "ELF path");
    ee_fixture::load_retail_payload(argv[1], g_ram);
    for (bool remaster : {false, true})
        for (auto timing : {Timing::BeforeDive, Timing::BeforeRest, Timing::AfterRequest, Timing::MishaAway})
            route(timing, remaster);
}
