#include "input/field_cpu.hpp"
#include "at1_scene_registry.hpp"
#include <cstring>

void game_service(ps2::Cpu&, unsigned, unsigned);
#include "stock/fixture.hpp"
#include "installed/fixture.hpp"

namespace {
using namespace ps2;
using ee_fixture::check;
constexpr unsigned Object = 0x1410000, Hero = 0xd0ad50, History = 0xd05fc8;
constexpr unsigned Field = 0xd088a0, Stack = 0x1850000, Return = 0x101010, Global = 0x1808000;
constexpr unsigned Inventory = 0xd26fb0, Stone = Inventory + 3 * 84, Core = Inventory + 3 * 109;
constexpr unsigned Card = 0x1a00000, Menu = 0x1500000;
unsigned interactions, launched;
auto execute = installed_raw::execute;

Cpu start() {
    Cpu c{};
    set32(c.r[28], Global);
    set32(c.r[29], Stack);
    set32(c.r[31], Return);
    c.budget = 10000000;
    return c;
}

int run(unsigned pc, unsigned a = 0, unsigned b = 0) {
    auto c = start();
    set32(c.r[4], a);
    set32(c.r[5], b);
    execute(c, pc, 0);
    check(c.pc == Return && c.r[29].w[0] == Stack, "unbalanced retail call");
    return c.r[2].sw[0];
}

void record(unsigned scene) {
    // The EVD start writer records completion and game time before dialogue.
    auto c = start();
    set32(c.r[17], scene);
    execute(c, 0x19615c, 0);
    check(c.pc == 0x19840c && ld8(History + 8 * scene), "event not recorded");
}

void approach(float x, float z, float height = 0) {
    auto real = [](unsigned address) { return std::bit_cast<float>(ld32(address)); };
    const float cell = real(0xa7866c), step = real(0xa78670);
    st16(Hero + 14, static_cast<unsigned>(real(0x829660) / step));
    st32(Hero + 24, ld32(0xa78a58));
    st32(Hero + 96, std::bit_cast<unsigned>(x * cell));
    st32(Hero + 100, std::bit_cast<unsigned>(-height * step));
    st32(Hero + 104, std::bit_cast<unsigned>(z * cell));
    st32(Hero + 416, 2 << 4);
}

void interact(bool confirm) {
    st32(0xadea30, confirm ? 0x2000 : 0);
    run(0x1b18dc, Hero);
}

void save_and_reload() {
    const auto spoken = ld8(History + 8 * 391);
    unsigned size = 0;
    for (unsigned i = 0; i < 38; ++i) size += ld32(0x58ed58 + i * 12 + 4);
    st32(Global - 30744, size);
    check(run(0x13b494) == Card, "save writer");
    st8(Stone, 0);
    st8(History + 8 * 391, !spoken);
    check(run(0x13b708, Card, size) == 0, "save checksum");
    check(ld8(Stone) == 1 && ld8(History + 8 * 391) == spoken, "pickup and memorial survived reload");
}

int first_craft() {
    // Result handler entry after the recipe UI accepts one Sharing Core.
    auto c = start();
    set32(c.r[20], Menu);
    set32(c.r[17], Menu + 0x28000);
    st16(Menu + 0x28000 + 28810, 109);
    st16(Menu + 0x28000 + 29984, 0xffff);
    st16(Menu + 59328 + 156, 1);
    execute(c, 0x3151e0, 0);
    check(c.pc == 0x31ffe8 && ld8(Core) == 1, "original Sharing Core grant");
    return std::int16_t(ld16(Menu + 0x28000 + 29984));
}

void setup(bool remaster, unsigned field = 657) {
    execute = remaster ? installed::execute : installed_raw::execute;
    interactions = launched = 0;
    std::memset(g_ram + History, 0, 8 * 976);
    std::memset(g_ram + Inventory, 0, 3 * 925);
    std::memset(g_ram + 0xd04d98, 0, 925);
    std::memset(g_ram + Object, 0, 624);
    std::memset(g_ram + 0xd0dbb0, 0, 352); // Clear both field interaction indicators.
    run(0x197a78);
    st16(Field, field);
    const auto descriptor = ld32(0x8422d4 + 76 * (field - 657)) + (field == 664 ? 52 : 0);
    check(ld16(descriptor) == 397, "original mineral object");
    run(0x1b8f18, Object, descriptor);
    check(ld32(Object) == descriptor && ld32(Object + 164) == ld32(descriptor + 36),
          "room constructor lost the original descriptor or payload");
    check(!(ld32(Object + 176) & 0x200), "mineral should not block the memorial approach");
}

void route(bool remaster, bool fast, float height) {
    setup(remaster);
    check(ld32(Object + 164) == 0x7fbef8 && ld32(0x7fbef8) == 0x10054, "one Soleil Stone");
    record(390);
    approach(17, 15.5f, height);
    interact(false);
    check(run(0x19c714) == (remaster ? 0 : Object), "pending memorial pickup prompt");
    check(run(0x1974b8, 657) == -1, "early approach outside the memorial event");
    interact(fast);
    if (!remaster && fast) {
        check(interactions == 1 && ld8(Stone) == 1 && !(ld32(Object + 176) & 256), "stock early pickup");
        check(first_craft() == -1, "stock first craft missed the transition");
        return;
    }
    interact(fast);
    check(interactions == 0 && !ld8(Stone) && (ld32(Object + 176) & 256), "premature stone pickup");
    check(!ld8(History + 8 * 391), "no synthetic completion");
    approach(17, 16.25f);
    check(run(0x1974b8, 657) == 391 && launched == 391, "authored memorial trigger");
    check(run(0x1974b8, 657) == -1, "conversation is single use");
    approach(17, 15.5f);
    interact(false);
    check(run(0x19c714) == Object, "original prompt after the conversation");
    interact(true);
    interact(true);
    check(interactions == 1 && ld8(Stone) == 1 && !(ld32(Object + 176) & 256), "one original pickup");
    save_and_reload();
    check(first_craft() == 392 && ld16(0xa7a7cc) == 1, "Misha craft transition");
    record(392);
    check(run(0x1974e0, 109) == -1, "completed scene cannot repeat");
}

void return_before_crafting(bool remaster) {
    // Load the result of an early retail pickup. The original conversation
    // still works before the first craft, without modifying saved data.
    setup(false);
    record(390);
    approach(17, 15.5f);
    interact(true);
    check(ld8(Stone) == 1 && !ld8(History + 8 * 391), "existing early pickup");
    execute = remaster ? installed::execute : installed_raw::execute;
    save_and_reload();
    approach(17, 16.25f);
    check(run(0x1974b8, 657) == 391 && launched == 391, "return to memorial before crafting");
    interact(true);
    check(interactions == 1 && ld8(Stone) == 1, "no second pickup");
    check(first_craft() == 392 && ld16(0xa7a7cc) == 1, "late conversation before crafting");
}
}

void game_service(ps2::Cpu& c, unsigned pc, unsigned) {
    using namespace ps2;
    switch (pc) {
    case 0x196030: // Observe the event chosen by the field. Omit cutscene playback.
        launched = c.r[4].w[0];
        record(launched);
        break;
    case 0x19840c: case 0x31ffe8: return; // Notification and result UI boundaries.
    case 0x100388: set32(c.r[2], Card); break;
    case 0x143538: break;
    case 0x3d5b7c: std::memset(g_ram + c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]); break;
    case 0x2d92cc: case 0x3d6918: case 0x3d6f50: break; // Item name and pickup message.
    case 0x146a30: ++interactions; break; // First pickup sound.
    case 0x125d78: case 0x126258: break; // Prompt sprite.
    case 0x138348: case 0x1c2690: case 0x1b2ed8: case 0x1b3e18:
    case 0x1b1730: case 0x19bfd4: case 0x199d18: break; // Animation, sound and item UI.
    default: throw std::runtime_error("unexpected game service " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}

int main(int argc, char** argv) {
    check(argc == 2, "ELF path");
    ee_fixture::load_retail_payload(argv[1], g_ram);
    at1::field::active_room_objects.replace({Object});
    at1_scene_registry::actors.set(0, Hero);
    st32(0xd11e20, Hero);
    st32(0xd13e98, Object);
    for (bool remaster : {false, true}) {
        route(remaster, false, 0);
        route(remaster, true, 0);
        route(remaster, true, 2);
        return_before_crafting(remaster);
        setup(remaster);
        record(384);
        approach(17, 15.5f);
        interact(true);
        check(ld8(Stone) == 1 && run(0x1974e0, 107) == 392 && !ld16(0xa7a7cc), "Aurica branch");
        setup(remaster);
        record(390);
        record(392);
        approach(17, 15.5f);
        interact(true);
        check(ld8(Stone) == 1 && !ld8(History + 8 * 391), "leave completed route history alone");
        setup(remaster, 664);
        record(390);
        approach(14, 14.5f);
        interact(true);
        check(!ld8(Stone) && ld8(Inventory + 3 * 85) == 1, "other mineral of the same kind");
    }
}
