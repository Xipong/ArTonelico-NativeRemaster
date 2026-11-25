#include "at1_native_lzr.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace ps2::at1_native_lzr {
namespace {
bool ram(std::uint32_t address, std::uint64_t size) noexcept {
    return address && address < kRamSize && size <= kRamSize - address;
}
bool overlap(std::uint32_t a, std::uint64_t an, std::uint32_t b, std::uint64_t bn) noexcept {
    return std::uint64_t(a) < std::uint64_t(b) + bn &&
           std::uint64_t(b) < std::uint64_t(a) + an;
}
std::uint32_t word(std::uint32_t address) noexcept {
    const auto *p = g_ram + address;
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}
struct Token {
    std::uint16_t count{}, distance{};
    std::uint8_t mode{}, value{};
};

// Exact costs from the pinned 0x1037F0..0x1039AC AOT body. The phase selects
// one of four different original flag-dispatch paths. Counts include the
// original loop branches and final flag reload, not host execution estimates.
unsigned cycles(unsigned mode, unsigned phase, unsigned count) noexcept {
    constexpr unsigned base[4][4] = {
        {29, 29, 29, 31}, {29, 26, 26, 29},
        {27, 29, 33, 26}, {35, 28, 24, 36}};
    if (!mode) return base[mode][phase];
    return base[mode][phase] + count * (mode == 2 ? 6u : 8u) + (count ? 0u : 1u);
}
}

bool decode_tokens(Cpu &c) noexcept {
    // No host state survives a call. A quick-save or thread switch contains
    // exactly the same original descriptor, cursors and registers as AOT.
    if (g_watch_on || c.budget < 0 || c.r[31].d[0] != 0x103a80u) return false;
    const auto stack = c.r[29].w[0], descriptor = c.r[4].w[0];
    const auto source = c.r[16].w[0], out_size = c.r[17].w[0];
    if (!ram(stack, 80) || (stack & 15) || descriptor != stack + 16 ||
        !ram(source, 16) || !ram(out_size, 4)) return false;
    for (const auto reg : {4u, 7u, 8u, 9u, 10u, 11u, 16u, 17u, 18u, 29u})
        if (c.r[reg].d[0] != c.r[reg].w[0]) return false;
    // Build-time binding covers the complete original decoder and wrapper.
    // These live sentinels also refuse patched guest code at the actual seam.
    if (word(0x1037bc) != 0x27bdfff0u || word(0x1037f0) != 0x012f7024u ||
        word(0x10397c) != 0x00094882u || word(0x103a44) != 0x0c0400e2u ||
        word(0x103a78) != 0x0c040defu || std::memcmp(g_ram + source, "LZR\0", 4))
        return false;
    const auto bits = word(source + 4), payload_size = word(source + 8);
    const auto output_size = word(source + 12), destination = word(descriptor);
    if (!bits || (bits & 1) || bits > 0x7ffffff0u || output_size != c.r[18].w[0] ||
        !ram(destination, output_size)) return false;
    const auto flag_size = (bits + 7) / 8;
    const auto source_size = std::uint64_t(16) + flag_size + payload_size;
    if (!ram(source, source_size) || overlap(source, source_size, stack, 80) ||
        overlap(destination, output_size, source, source_size) ||
        overlap(destination, output_size, stack, 80) ||
        overlap(destination, output_size, out_size, 4) ||
        overlap(destination, output_size, 0x1037bc, 0x308)) return false;
    const auto flags = source + 16, payload = flags + flag_size;
    if (word(descriptor + 8) != flags || word(descriptor + 12) != bits ||
        word(descriptor + 16) != payload || word(descriptor + 20) != payload_size)
        return false;
    auto index = c.r[7].w[0], cursor = c.r[10].w[0], output = c.r[11].w[0];
    const auto tokens = bits / 2, payload_end = payload + payload_size;
    const auto output_end = destination + output_size;
    if (index >= tokens || c.r[8].w[0] != flags + index / 4 ||
        c.r[9].w[0] != (192u >> (2 * (index & 3))) ||
        c.r[15].d[0] != g_ram[flags + index / 4] ||
        cursor < payload || cursor > payload_end ||
        output < destination || output > output_end) return false;

    // Validate the ENTIRE selected batch before writing any output or CPU
    // state. Fixed storage bounds host work and avoids allocation failures.
    std::array<Token, 256> plan{};
    unsigned planned = 0, charge = 0;
    while (index < tokens && planned < plan.size()) {
        Token token;
        token.mode = (g_ram[flags + index / 4] >> (6 - 2 * (index & 3))) & 3;
        const auto available = payload_end - cursor;
        unsigned consumed = 0;
        if (!token.mode) {
            if (!available) return false;
            token.count = 1; consumed = 1;
        } else if (token.mode == 1) {
            if (!available) return false;
            token.count = g_ram[cursor]; consumed = 1u + token.count;
            if (consumed > available) return false;
        } else {
            if (available < 2) return false;
            consumed = 2;
            if (token.mode == 2) {
                token.count = g_ram[cursor]; token.value = g_ram[cursor + 1];
            } else {
                token.count = g_ram[cursor + 1] & 15;
                token.distance = (unsigned(g_ram[cursor]) << 4) | (g_ram[cursor + 1] >> 4);
                if (!token.distance || token.distance > output - destination) return false;
            }
        }
        if (token.count > output_end - output) return false;
        const auto cost = cycles(token.mode, index & 3, token.count);
        // Crossing a possible original preemption stays with the unchanged
        // AOT token. Its exact inner-loop continuation handles partial runs.
        if (cost > unsigned(c.budget) - charge) break;
        cursor += consumed; output += token.count; ++index;
        if (index == tokens && (cursor != payload_end || output != output_end)) return false;
        plan[planned++] = token; charge += cost;
    }
    if (!planned) return false;

    auto from = c.r[10].w[0], to = c.r[11].w[0];
    for (unsigned i = 0; i < planned; ++i) {
        const auto &token = plan[i];
        scene_registry_revision::written(to,token.mode?token.count:1);
        if (!token.mode) {
            g_ram[to++] = g_ram[from++];
        } else {
            c.r[12].d[0] = c.r[13].d[0] = token.count;
            if (token.mode == 1) {
                std::memcpy(g_ram + to, g_ram + from + 1, token.count);
                from += 1u + token.count;
            } else if (token.mode == 2) {
                std::memset(g_ram + to, token.value, token.count); from += 2;
            } else {
                // Forward references repeat newly decoded bytes; memmove is
                // not equivalent. Expand the known periodic prefix each time:
                // distance + copied bytes precede the next destination, so
                // every memcpy remains disjoint. A one-byte period is a fill.
                if (token.distance == 1) {
                    std::memset(g_ram + to, g_ram[to - 1], token.count);
                } else {
                    unsigned copied = 0;
                    while (copied < token.count) {
                        const auto chunk = std::min<unsigned>(token.distance + copied, token.count - copied);
                        std::memcpy(g_ram + to + copied, g_ram + to - token.distance, chunk);
                        copied += chunk;
                    }
                }
                from += 2;
            }
            to += token.count;
        }
    }
    c.r[7].d[0] = index;
    c.r[8].d[0] = flags + index / 4;
    c.r[9].d[0] = 192u >> (2 * (index & 3));
    c.r[10].d[0] = cursor; c.r[11].d[0] = output;
    c.r[14].d[0] = 0;
    c.r[15].d[0] = index == tokens ? 0 : g_ram[flags + index / 4];
    c.budget -= static_cast<std::int32_t>(charge);
    return index == tokens;
}

}
