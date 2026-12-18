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
constexpr unsigned Dive = 0x1978c0, Field = 0x1974b8, Inn = 0x1977f0, Unlocked = 0x312568;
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
    auto c = start();
    set32(c.r[17], scene);
    execute(c, 0x19615c, 0);
    check(c.pc == 0x19840c && ld8(History + 8 * scene), "event not recorded");
}

void save_and_reload(bool switch_to_remaster = false) {
    unsigned size = 0;
    for (unsigned i = 0; i < 38; ++i) size += ld32(0x58ed58 + i * 12 + 4);
    st32(Global - 30744, size);
    check(run(0x13b494) == Card, "save writer");
    std::memset(g_ram + History, 0, 8 * 976);
    if (switch_to_remaster) {
        execute = installed::execute;
        run(0x197a78);
    }
    check(run(0x13b708, Card, size) == 0, "save checksum");
}

void talk_level(unsigned level) {
    std::memset(g_ram + Talks, 0, 8 * 254);
    for (unsigned i = 0; i < 254; ++i) {
        const auto row = 0x7361b0 + 28 * i;
        if (ld16(row + 12) <= level && ld16(row) <= 2) st8(Talks + 8 * i, 3);
    }
    check(run(0x18b388, 1) == int(level) && run(0x18b388, 2) == int(level), "Talk Matters level");
}

void setup(bool remaster) {
    execute = remaster ? installed::execute : installed_raw::execute;
    std::memset(g_ram + History, 0, 8 * 976);
    talk_level(4);
    st16(Party, 0);
    st16(Party + 2, 1);
    st16(Party + 4, 2);
    st16(Party + 32, 3);
    run(0x197a78);
    // Previous dive entries and the two level-three exits.
    for (unsigned event : {587, 594, 602, 608, 700, 709, 716, 725}) record(event);
}

struct Heroine {
    unsigned id;
    int code, first_shop, first_inn, second_shop, second_inn;
};
constexpr Heroine Aurica{1, 726, 953, 954, 857, 859}, Misha{2, 609, 955, 956, 858, 860};

void prerequisites(Heroine heroine, bool remaster) {
    setup(remaster);
    check(run(Dive, heroine.id) == heroine.code, "dive entry");
    talk_level(3);
    check(run(Field, 7) == -1, "shop still requires level four");
    talk_level(4);
    check(run(Field, 7) == heroine.first_shop, "shop conversation");
    st16(Party + 2 * heroine.id, 3);
    check(run(Inn, 20) == -1, "inn still requires the heroine");
    st16(Party + 2 * heroine.id, heroine.id);
    check(run(Inn, 20) == heroine.first_inn, "installation after reunion");
}

void split_party(Heroine first, Heroine second, bool remaster) {
    setup(remaster);
    check(run(Dive, first.id) == first.code && run(Field, 7) == first.first_shop, "first conversation");
    check(run(Dive, second.id) == second.code && run(Field, 7) == second.second_shop, "second conversation");
    st16(Party + 2 * first.id, 3);
    check(run(Inn, 20) == second.second_inn && run(Inn, 20) == -1, "available heroine need not wait");
    save_and_reload();
    st16(Party + 2 * first.id, first.id);
    check(run(Inn, 20) == (remaster ? first.first_inn : -1), "missing installation after reunion");
    check(run(Inn, 20) == -1, "no repeat after reunion");
}

void other_inn_scenes(bool remaster) {
    setup(remaster);
    check(run(Dive, 2) == Misha.code && run(Dive, 1) == Aurica.code, "both codes before the shop");
    check(run(Field, 7) == Aurica.first_shop && run(Field, 7) == Misha.second_shop, "original shop order");
    // Isolate the selector with eligible events on both sides of the pair.
    record(154);
    record(785);
    st16(Party + 6, 7);
    st16(Party + 32, 4);
    check(run(Inn, 30) == 167, "earlier inn story retained priority");
    if (remaster) check(run(Inn, 30) == Aurica.first_inn, "first installation");
    check(run(Inn, 30) == Misha.second_inn && run(Inn, 30) == 957, "Shurelia retained priority");
}

void route(Heroine first, Heroine second, unsigned shop, unsigned inn, bool paired, bool remaster) {
    setup(remaster);
    check(run(Field, shop) == -1 && run(Inn, inn) == -1, "level alone cannot unlock Install");
    check(run(Dive, first.id) == first.code && run(Field, shop) == first.first_shop, "first conversation");
    check(run(Inn, 7) == -1 && !run(Unlocked, first.id - 1), "only an inn can start installation");
    if (!paired) {
        check(run(Inn, inn) == first.first_inn && run(Inn, inn) == -1, "single level-four route");
        check(run(Unlocked, first.id - 1) && !run(Unlocked, second.id - 1), "only first heroine unlocked");
    }
    check(run(Dive, second.id) == second.code && run(Field, shop) == second.second_shop, "second conversation");
    check(run(Field, shop) == -1, "shop cannot offer twice");
    if (paired && !remaster) {
        check(run(Inn, inn) == second.second_inn && run(Inn, inn) == -1, "original loses the first install");
        check(!run(Unlocked, first.id - 1) && run(Unlocked, second.id - 1), "original menu lock");
        // An existing slot can already have played the second, shorter scene.
        save_and_reload(true);
        check(run(Inn, inn) == first.first_inn, "finish the missing first installation");
    } else {
        if (paired) {
            save_and_reload();
            check(run(Inn, inn) == first.first_inn, "both conversations must keep the first installation");
        }
        save_and_reload();
        check(run(Unlocked, first.id - 1) && !run(Unlocked, second.id - 1), "first installation saved");
        check(run(Inn, inn) == second.second_inn, "follow-up on the next stay");
    }
    save_and_reload();
    check(run(Unlocked, 0) && run(Unlocked, 1) && !run(Unlocked, 2), "both menu unlocks, not Shurelia");
    check(run(Inn, inn) == -1 && run(Field, shop) == -1, "no repeat after reload");
}
}

void game_service(ps2::Cpu& c, unsigned pc, unsigned) {
    using namespace ps2;
    switch (pc) {
    case 0x196030: record(c.r[4].w[0]); break; // Actual history writer without playing the cutscene.
    case 0x19840c: return;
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
    for (bool remaster : {true, false}) {
        other_inn_scenes(remaster);
        for (auto first : {Aurica, Misha}) {
            const auto second = first.id == 1 ? Misha : Aurica;
            prerequisites(first, remaster);
            split_party(first, second, remaster);
            for (auto shop : {7, 6, 8})
                for (auto inn : {20, 4, 30, 38}) {
                    route(first, second, shop, inn, false, remaster);
                    route(first, second, shop, inn, true, remaster);
                }
        }
    }
}
