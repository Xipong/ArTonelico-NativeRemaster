// Source-extracted original decoder/type0/type1/flush/wrapper/epilogue.
// Only SDK submission, final sprite raster and native font/sink are controlled.
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "at1_texture_labels.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watch"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("MMIO"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("MMIO"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("MMIO"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("MMIO"); }
namespace at1_name_text { bool observe(Cpu &, std::uint32_t) { return false; } }
}
#include "texture_label_consumers.hpp"
namespace {
using namespace ps2;
constexpr unsigned context = 0x1600000, widget = 0x1500000, stack = 0x1f00000;
unsigned original_sprites = 0, submissions = 0, flushes = 0;
bool reject = false, styled = false, scratch = true;
int expected_x = 96;
at1::native_ui::Canvas last;
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
bool font(char32_t c, at1::native_ui::Glyph &g) {
    // A small recognizable controlled glyph with bearings, not a full square.
    g.advance = 10;
    if (c != U' ') for (int y = 4; y < 21; ++y) for (int x = 2; x < 11; ++x)
        g.alpha4[y * 12 + x / 2] |= std::uint8_t(15 << ((x & 1) * 4));
    return true;
}
bool sink(const at1::native_ui::Canvas &canvas) {
    check(at1::native_ui::valid(canvas), "canvas bounds");
    check(canvas.x == expected_x && canvas.y == 19 && canvas.width == 68 && canvas.height == 25, "actual Help title origin/centering lost");
    check(ld32(context + 48) == 0 && flushes, "native draw overtook real flush");
    last = canvas;
    if (reject) return false;
    ++submissions; return true;
}
void run(unsigned index, unsigned kind) {
    std::memcpy(g_ram + widget, g_ram + 0x419760, 48);
    st16(widget + 4, kind ? 130 : 96); st16(widget + 6, 19);
    st16(widget + 8, std::uint16_t(index)); st16(widget + 10, 0);
    st32(widget + 12, kind); st32(widget + 28, 0);
    st32(context, scratch ? 0x70000010 : 0x1700010); st32(context + 4, scratch ? 0x70000000 : 0x1700000); st32(context + 48, 1); st32(context + 64, 0); st32(context + 100, 0);
    Cpu c{}; c.budget = 100000;
    c.r[4].d[0] = context; c.r[5].d[0] = widget;
    c.r[6].d[0] = 1728 * 16; c.r[7].d[0] = 1824 * 16;
    c.r[28].d[0] = 0xa7ea70; c.r[29].d[0] = stack; c.r[31].d[0] = 0x11907c;
    st32(0xa7ea70 - 32408, scratch ? 0x70000000 : 0x1700000); st32(0xa7ea70 - 32404, scratch ? 0x70002000 : 0x1701000);
    st32(0xa7ea70 - 32400, 0x1708000); st32(0xa7ea70 - 32396, 0x1709000);
    st32(0xa7a778, 0x40808080); st32(0xc265dc, 64);
    const auto table = std::vector<std::uint8_t>(g_ram + 0x411c18, g_ram + 0x411c18 + 400);
    gen::unit_0005(c, 148, 0);
    check(c.pc == 0x11907c && c.r[29].d[0] == stack, "original frame/return not restored");
    check(std::equal(table.begin(), table.end(), g_ram + 0x411c18), "original sprite/navigation table changed");
    check(ld32(0xa7a778) == 0x40808080, "global fade/tint changed");
}
}
namespace gen {
void fixture_external(Cpu &c, unsigned unit, unsigned entry, unsigned) {
    if (unit == 5 && entry == 24) {
        check(c.r[4].d[0] == context, "SDK-clobbered a0 reached original sprite");
        ++original_sprites;
    }
    else if (unit == 0x8f && (entry == 253 || entry == 132 || entry == 239)) { if (entry == 239) ++flushes; c.r[4].d[0] = 0xfee00000; }
    else if (unit != 0x8b || entry != 123) throw std::runtime_error("unexpected original boundary");
    c.pc = c.r[31].w[0];
}
void dispatch(Cpu &c, unsigned, unsigned depth) {
    if (c.pc == 0x118b58) { unit_0006(c, 43, depth); return; }
    throw std::runtime_error("foreign original dispatch");
}
}
int main(int argc, char **argv) {
    try {
        check(argc == 3, "ELF and mode required");
        std::ifstream file(argv[1], std::ios::binary);
        std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)), {});
        check(elf.size() > 4096, "ELF missing");
        std::memcpy(g_ram + 0x100000, elf.data() + 4096, elf.size() - 4096);
        at1::native_ui::install(sink, font);
        if (std::string(argv[2]) != "no-font")
            check(at1_texture_labels::install_font(font, 20), "explicit controlled caption font not installed");
        styled = std::string(argv[2]) == "styled";
        const bool enabled = at1_texture_labels::draw_contract_verified && (std::string(argv[2]) == "enabled" || styled);
        run(19, 1);  // actual observed Help uses center kind1
        if (enabled) {
            check(submissions == 1 && original_sprites == 0, "native catalog has no actual kind1 consumer");
            check(std::any_of(last.rgba.begin(), last.rgba.end(), [](auto p) { return (p >> 24) > 0 && (p >> 24) <= 64; }), "fade/ink absent");
            if (styled) {
                check(std::find(last.rgba.begin(), last.rgba.end(), 0x40f8eae4u) != last.rgba.end(), "pearl fill not consumed");
                check(std::find(last.rgba.begin(), last.rgba.end(), 0x2253332au) != last.rgba.end(), "half-pixel navy outline not consumed");
                int left = 1000, right = -1;
                for (unsigned y = 0; y < last.height; ++y) for (unsigned x = 0; x < last.width; ++x)
                    if (last.rgba[y * last.width + x] >> 24) { left = std::min(left, int(x)); right = std::max(right, int(x)); }
                check(std::abs(left - (int(last.width) - right - 1)) <= 1, "center alignment not consumed");
            }
            scratch = false; expected_x = 96; run(19, 0); scratch = true;
            check(submissions == 2 && original_sprites == 0, "kind0 not consumed");
            reject = true; run(19, 1); reject = false;
            check(original_sprites == 1 && submissions == 2, "renderer refusal lost original sprite");
            run(13, 1); // English/omake sibling: no confirmed label
            check(original_sprites == 2 && submissions == 2, "unknown decorative sibling replaced");
            g_watch_on = true; run(19, 1); // watched stores themselves must not trip: watch range is empty
            g_watch_on = false;
            check(original_sprites == 3, "watch admission failed");
        } else check(submissions == 0 && original_sprites == 1, "missing/corrupt opt-in enabled Russian");
        std::cout << "{\"original_sprites\":" << original_sprites << ",\"native_submissions\":" << submissions << ",\"actual_original_flushes\":" << flushes << ",\"game_launched\":false}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
