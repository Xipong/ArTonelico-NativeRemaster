#include "input/field_cpu.hpp"
#include <cstring>

void game_service(ps2::Cpu&, unsigned, unsigned);
#include "stock/fixture.hpp"
#include "installed/fixture.hpp"

namespace {
using namespace ps2;
using ee_fixture::check;
constexpr unsigned Actor = 0xd03c70, Inventory = 0xd26fb0, Menu = 0x1500000;
constexpr unsigned Stack = 0x1850000, Return = 0x101010, Global = 0xa7ea70, Card = 0x1a00000;
constexpr unsigned Fighter = 0x1900000, Attacker = Fighter + 0x10000;
auto execute = installed_raw::execute;

int run(unsigned pc, int a0 = 0, int a1 = 0, int a2 = 0, int a3 = 0, int t0 = 0) {
    Cpu c{};
    set32(c.r[28], Global);
    set32(c.r[29], Stack);
    set32(c.r[31], Return);
    c.budget = 10000000;
    set32(c.r[4], a0);
    set32(c.r[5], a1);
    set32(c.r[6], a2);
    set32(c.r[7], a3);
    set32(c.r[8], t0);
    execute(c, pc, 0);
    if (pc == 0x1d6858) {
        check(c.pc == 0x1d6904, "battle actor initialized");
        return 0;
    }
    if (pc == 0x1f1d24) {
        check(c.pc == 0x1f1e00, "damage before skill and status modifiers");
        return c.r[16].sw[0];
    }
    check(c.pc == Return && c.r[29].w[0] == Stack, "unbalanced retail call");
    return c.r[2].sw[0];
}

void save_and_reload() {
    unsigned size = 0;
    for (unsigned i = 0; i < 38; ++i) size += ld32(0x58ed58 + i * 12 + 4);
    st32(Global - 30744, size);
    unsigned char actors[228 * 8], items[3 * 925];
    std::memcpy(actors, g_ram + Actor, sizeof actors);
    std::memcpy(items, g_ram + Inventory, sizeof items);
    check(run(0x13b494) == Card, "GAMEFILE writer");
    std::memset(g_ram + Actor, 0, sizeof actors);
    std::memset(g_ram + Inventory, 0, sizeof items);
    check(run(0x13b708, Card, size) == 0, "GAMEFILE checksum and restore");
    check(!std::memcmp(actors, g_ram + Actor, sizeof actors) &&
          !std::memcmp(items, g_ram + Inventory, sizeof items), "party or items changed on reload");
}

void stats(int attack, int defense) {
    check(ld16(Actor + 48) == attack && ld16(Actor + 52) == defense, "Lyner equipment stats");
    run(0x1d6858, Fighter, 0);
    check(run(0x1d74fc, Fighter, 4) == attack && run(0x1d74fc, Fighter, 6) == defense,
          "battle read different stats");
}

int count(int item) { return ld8(Inventory + 3 * item); }

void equip(int part, int item) {
    constexpr int category[] = {6, 1, 0}; // Weapon, armor, accessory.
    check(run(0x2d7768, item) == category[part], "correct equipment category");
    const unsigned mask = run(0x2d88ec, item);
    check(mask && ld16(mask) && count(item) == 1, "available to Lyner");
    run(0x185170, 0, part, item);
    check(run(0x185314, 0, part) == item && !count(item), "gear equipped once");
}

void socket(int part, int slot, int item) {
    const unsigned sockets = run(0x2d84b0, run(0x185314, 0, part));
    check(sockets && ld16(sockets + 2 * slot) && run(0x2d8e3c, item) <= slot + 1,
          "compatible socket");
    check(run(0x2d7768, item) == 7 && run(0x2d8f74, item) == 3 && count(item) == 1,
          "equipment crystal in inventory");
    constexpr unsigned selection = Menu + 0x18000;
    st16(selection + 2006, 0);
    st16(selection + 2008, part);
    st16(selection + 2034, slot);
    st16(selection + 2036, item);
    check(!run(0x30fa98, Menu), "no duplicate-effect warning");
    run(0x185bd0, 0, part, slot, item);
    check(run(0x185c90, 0, part, slot) == item && !count(item), "crystal installed once");
}

void removal(bool remaster) {
    // The accessory has no ATK or DEF of its own. Only its crystal changes them.
    run(0x2c1134, Menu, 0);
    check(run(0x30d794, 0, 2, -1) == 1, "unequip warning includes the crystal");
    run(0x2c1200, Menu, 2, -1);
    check(std::int16_t(ld16(Menu + 4542)) == (remaster ? -500 : 0) &&
          std::int16_t(ld16(Menu + 4546)) == (remaster ? 580 : 0), "unequip preview");
    check(!count(530) && run(0x185c90, 0, 2, 0) == 530, "preview detached the crystal");
    stats(740, 1);
    run(0x185170, 0, 2, -1);
    stats(240, 581);
    check(count(530) == 1 && count(0) == 1 && run(0x185c90, 0, 2, 0) == -1,
          "old crystal and gear returned once");
}

void route(bool remaster) {
    execute = remaster ? installed::execute : installed_raw::execute;
    st16(0xd04390, 0);
    st16(0xd043b0, 1);
    // New game initializers, not imposed base stats. Use the same actor 3 as
    // an attack source in both isolated damage computations.
    run(0x184b14, 3);
    run(0x1d6858, Attacker, 3);
    run(0x184b14, 0);
    stats(173, 196);
    for (int item : {196, 28, 0, 530, 419, 417, 11, 14, 418}) run(0x31aba0, item, 1);
    equip(0, 196);
    equip(1, 28);
    equip(2, 0);
    stats(240, 581);
    socket(2, 0, 530); // +500 ATK, -1000 DEF.
    stats(740, 1);
    removal(remaster);

    // Check an ordinary 50% trade-off, including retail integer truncation.
    socket(1, 2, 417);
    stats(360, 291);
    run(0x185bd0, 0, 1, 2, -1);
    equip(2, 0);
    socket(2, 0, 530);
    socket(0, 1, 419);
    stats(1480, 1);
    check(run(0x1f1d24, 0, Attacker, Fighter, 0, 100) == 1000, "damage at 100% loss");
    save_and_reload();
    stats(1480, 1);
    run(0x2c1134, Menu, 0);
    run(0x2c1454, Menu, 1, 2, 417);
    check(ld16(Menu + 4542) == 370 && ld16(Menu + 4546) == (remaster ? 0 : 208),
          "crystal preview");
    stats(1480, 1);
    socket(1, 2, 417);
    // 581 - 1000 = -419. Stock subtracts -628 from -419 at 150% loss.
    stats(1850, remaster ? 1 : 209);
    save_and_reload();
    stats(1850, remaster ? 1 : 209);
    check(run(0x1f1d24, 0, Attacker, Fighter, 0, 100) == (remaster ? 1000 : 96),
          "extra defense penalty reduced incoming damage");
    // A replacement may keep some sockets but close others.
    equip(2, 11);
    check(run(0x185c90, 0, 2, 0) == 530 && !count(530), "compatible crystal retained");
    socket(2, 3, 418);
    stats(2405, remaster ? 1 : 523);
    run(0x2c1134, Menu, 0);
    run(0x2c1200, Menu, 2, 14);
    check(std::int16_t(ld16(Menu + 4542)) == -1625 &&
          std::int16_t(ld16(Menu + 4546)) == (remaster ? 0 : -522), "partial replacement preview");
    equip(2, 14);
    check(count(530) == 1 && run(0x185c90, 0, 2, 3) == 418, "surviving socket");
    stats(780, 1);
    run(0x185bd0, 0, 2, 3, -1);
    stats(600, 1); // Positive base defense, same 150% trade-off.
    run(0x185bd0, 0, 0, 1, -1);
    stats(360, 291);
    check(count(530) == 1 && count(419) == 1 && !count(417), "inventory after reload");
}
}

void game_service(ps2::Cpu& c, unsigned pc, unsigned) {
    using namespace ps2;
    switch (pc) {
    case 0x2c1050: break; // Menu art refresh, after original stat copy.
    case 0x1d6904: case 0x1f1e00: return;
    case 0x100388: set32(c.r[2], Card); break;
    case 0x143538: break;
    case 0x3d5b7c: std::memset(g_ram + c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]); break;
    default: throw std::runtime_error("unexpected game service " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}

int main(int argc, char** argv) {
    check(argc == 2, "ELF path");
    for (bool remaster : {false, true}) {
        std::memset(g_ram, 0, sizeof g_ram);
        ee_fixture::load_retail_payload(argv[1], g_ram);
        route(remaster);
    }
}
