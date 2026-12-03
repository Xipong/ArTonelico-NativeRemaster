#include "at1_native_lzr.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace ps2::at1_native_lzr {
namespace {
bool ram(std::uint32_t address, std::uint64_t size) noexcept {
    return address && address < kRamSize && size <= kRamSize - address;
}
bool overlap(std::uint32_t a, std::uint64_t an, std::uint32_t b, std::uint64_t bn) noexcept {
    return std::uint64_t(a) < std::uint64_t(b) + bn &&
           std::uint64_t(b) < std::uint64_t(a) + an;
}
std::uint32_t word(const std::uint8_t *p) noexcept {
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}
std::uint32_t word(std::uint32_t address) noexcept { return word(g_ram + address); }
struct Token {
    std::uint16_t count{}, distance{}, consumed{};
    std::uint8_t mode{}, value{};
};

std::optional<Token> read_token(unsigned mode, std::span<const std::uint8_t> payload,
                                std::size_t written, std::size_t room) noexcept {
    if (payload.size() < (mode < 2 ? 1u : 2u)) return {};
    Token token;
    token.mode = static_cast<std::uint8_t>(mode);
    token.consumed = 1;
    if (mode == 0) {
        token.count = 1;
        token.value = payload[0];
    } else if (mode == 1) {
        token.count = payload[0];
        token.consumed += token.count;
    } else {
        token.consumed = 2;
        if (mode == 2) {
            token.count = payload[0];
            token.value = payload[1];
        } else {
            token.count = payload[1] & 15;
            token.distance = (unsigned(payload[0]) << 4) | (payload[1] >> 4);
            if (!token.distance || token.distance > written) return {};
        }
    }
    if (token.consumed > payload.size() || token.count > room) return {};
    return token;
}

void write_token(const Token &token, const std::uint8_t *source, std::uint8_t *out) noexcept {
    switch (token.mode) {
    case 0:
        *out = token.value;
        break;
    case 1:
        std::memcpy(out, source + 1, token.count);
        break;
    case 2:
        std::memset(out, token.value, token.count);
        break;
    case 3:
        // A reference can extend into the bytes it has just generated.
        if (token.distance == 1) {
            std::memset(out, out[-1], token.count);
        } else {
            unsigned copied = 0;
            while (copied < token.count) {
                const auto chunk = std::min<unsigned>(token.distance + copied, token.count - copied);
                std::memcpy(out + copied, out - token.distance, chunk);
                copied += chunk;
            }
        }
        break;
    }
}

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

std::vector<std::uint8_t> decode(std::span<const std::uint8_t> source, std::size_t maximum_size) {
    if (source.size() < 16 || std::memcmp(source.data(), "LZR\0", 4))
        throw std::runtime_error("Invalid resource LZR header");
    const std::uint64_t bits = word(source.data() + 4);
    const auto flag_bytes = (bits + 7) / 8;
    const auto body_bytes = word(source.data() + 8);
    const auto size = word(source.data() + 12);
    if ((bits & 1u) || size > maximum_size || 16 + flag_bytes + body_bytes != source.size())
        throw std::runtime_error("Invalid resource LZR sizes");
    auto encoded = source.subspan(16 + flag_bytes);
    std::vector<std::uint8_t> decoded(size);
    std::size_t written = 0;
    for (std::size_t index = 0; index < bits / 2; ++index) {
        const auto mode = (source[16 + index / 4] >> (6 - 2 * (index & 3))) & 3u;
        const auto token = read_token(mode, encoded, written, size - written);
        if (!token) throw std::runtime_error("Invalid resource LZR token");
        if (token->count) write_token(*token, encoded.data(), decoded.data() + written);
        encoded = encoded.subspan(token->consumed);
        written += token->count;
    }
    if (written != size || !encoded.empty())
        throw std::runtime_error("Resource LZR did not consume its complete span");
    return decoded;
}

bool decode_tokens(Cpu &c) noexcept {
    // No host state survives a call. A quick-save or thread switch contains
    // exactly the same original descriptor, cursors and registers as AOT.
    if (c.budget < 0 || c.r[31].d[0] != 0x103a80u) return false;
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
        const auto mode = (g_ram[flags + index / 4] >> (6 - 2 * (index & 3))) & 3;
        const auto token = read_token(mode, {g_ram + cursor, payload_end - cursor},
                                      output - destination, output_end - output);
        if (!token) return false;
        const auto cost = cycles(token->mode, index & 3, token->count);
        // Crossing a possible preemption stays with the general native token
        // engine, which owns the exact partially copied continuation.
        if (cost > unsigned(c.budget) - charge) break;
        cursor += token->consumed; output += token->count; ++index;
        if (index == tokens && (cursor != payload_end || output != output_end)) return false;
        plan[planned++] = *token; charge += cost;
    }
    if (!planned) return false;

    auto from = c.r[10].w[0], to = c.r[11].w[0];
    // The complete contiguous output was validated above and this batch has
    // no preemption or mapped callbacks. Invalidate its owners once before
    // writing, rather than revisiting the same proof pages for every token.
    scene_registry_revision::written(to, output - to);
    for (unsigned i = 0; i < planned; ++i) {
        const auto &token = plan[i];
        if (token.mode) c.r[12].d[0] = c.r[13].d[0] = token.count;
        if (token.count) write_token(token, g_ram + from, g_ram + to);
        from += token.consumed;
        to += token.count;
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

namespace {
void set32(Reg128 &reg, std::uint32_t value) {
    reg.sd[0] = static_cast<std::int32_t>(value);
}
bool suspend(Cpu &c, Continuation next) {
    if (c.budget < 0 && preempt(c)) {
        c.pc = static_cast<unsigned>(next) | kUnwind;
        return true;
    }
    return false;
}

// The four 2-bit flag phases take different routes through the retail
// dispatcher. Collapse those branches, retaining their charge and the scratch
// value visible to the first payload read. A cost after that read matters when
// a mapped source has side effects or throws.
enum class Kind { Literal, Run, Fill, Reference, Invalid };
struct Dispatch { Kind kind; unsigned before, after, scratch; };
Dispatch dispatch(std::uint64_t flag) {
    switch (flag) {
    case 0:   return {Kind::Literal,   15, 0,   1};
    case 1:   return {Kind::Run,       15, 0,   1};
    case 4:   return {Kind::Run,       13, 1,   0};
    case 16:  return {Kind::Run,       13, 1,  32};
    case 64:  return {Kind::Run,       17, 0,  64};
    case 2:   return {Kind::Fill,       9, 1,   1};
    case 8:   return {Kind::Fill,      19, 0,   8};
    case 32:  return {Kind::Fill,      15, 0,  32};
    case 128: return {Kind::Fill,      12, 1,   1};
    case 3:   return {Kind::Reference, 15, 0,   1};
    case 12:  return {Kind::Reference,  4, 1,   1};
    case 48:  return {Kind::Reference,  8, 1,   1};
    case 192: return {Kind::Reference, 16, 0, 192};
    }
    const auto signed_flag = static_cast<std::int64_t>(flag);
    if (signed_flag < 3) return {Kind::Invalid, 17, 0, 1};
    if (signed_flag < 13) return {Kind::Invalid, 21, 0, 8};
    if (signed_flag < 49) return {Kind::Invalid, 17, 0, 32};
    if (signed_flag < 129) return {Kind::Invalid, 19, 0, 64};
    return {Kind::Invalid, 18, 0, 192};
}

// Literal and backreference runs share their copy/count protocol. A reference
// reads the growing output, never a snapshot or memmove. At a suspension the
// next byte is already fetched, exactly as in the original branch delay slot.
bool copy_run(Cpu &c, bool reference) {
    auto &source = c.r[reference ? 14 : 10];
    const auto continuation = reference ? Continuation::ReferenceRun : Continuation::LiteralRun;
    for (;;) {
        st8(c.r[11].w[0], static_cast<std::uint8_t>(c.r[15].w[0]));
        set32(source, source.w[0] + 1u);
        set32(c.r[13], c.r[13].w[0] + 1u);
        c.r[15].d[0] = c.r[13].sd[0] < c.r[12].sd[0];
        c.budget -= 6;
        set32(c.r[11], c.r[11].w[0] + 1u);
        if (!c.r[15].d[0]) return false;
        c.budget -= 2;
        c.r[15].d[0] = ld8(source.w[0]);
        if (suspend(c, continuation)) return true;
    }
}

bool fill_run(Cpu &c, bool already_stored) {
    if (!already_stored) {
        st8(c.r[11].w[0], static_cast<std::uint8_t>(c.r[14].w[0]));
        --c.budget;
    }
    for (;;) {
        set32(c.r[13], c.r[13].w[0] + 1u);
        c.r[15].d[0] = c.r[13].sd[0] < c.r[12].sd[0];
        c.budget -= 4;
        set32(c.r[11], c.r[11].w[0] + 1u);
        if (!c.r[15].d[0]) return false;
        c.budget -= 2;
        // The fill's delay slot writes ahead of its saved continuation. Never
        // replay this store on a FillStored resume (MMIO observes it).
        st8(c.r[11].w[0], static_cast<std::uint8_t>(c.r[14].w[0]));
        if (suspend(c, Continuation::FillStored)) return true;
    }
}
}

Result decode(Cpu &c, Continuation from) {
    bool finish_token = from != Continuation::Token;
    switch (from) {
    case Continuation::LiteralRun:
        if (copy_run(c, false)) return Result::Suspended;
        break;
    case Continuation::ReferenceRun:
        if (copy_run(c, true)) return Result::Suspended;
        break;
    case Continuation::FillRun: case Continuation::FillStored:
        if (fill_run(c, from == Continuation::FillStored)) return Result::Suspended;
        break;
    case Continuation::Token: break;
    }
    for (;;) {
        if (!finish_token) {
            if (decode_tokens(c)) return Result::Complete;
            c.r[14].d[0] = c.r[9].d[0] & c.r[15].d[0];
            const auto token = dispatch(c.r[14].d[0]);
            c.r[15].d[0] = token.scratch;
            c.budget -= static_cast<int>(token.before);
            if (token.kind == Kind::Invalid) {
                c.r[4].sd[0] = 0x950000;
                return Result::Diagnostic;
            }
            const auto first = ld8(c.r[10].w[0]);
            if (token.kind == Kind::Run || token.kind == Kind::Fill) c.r[12].d[0] = first;
            else c.r[15].d[0] = first;
            c.budget -= static_cast<int>(token.after);
            if (token.kind == Kind::Literal) {
                st8(c.r[11].w[0], first);
                set32(c.r[10], c.r[10].w[0] + 1u);
                c.budget -= 4;
                set32(c.r[11], c.r[11].w[0] + 1u);
            } else if (token.kind == Kind::Run) {
                set32(c.r[10], c.r[10].w[0] + 1u);
                c.budget -= 3;
                c.r[13].d[0] = 0;
                if (c.r[12].d[0]) {
                    c.r[15].d[0] = ld8(c.r[10].w[0]);
                    --c.budget;
                    if (copy_run(c, false)) return Result::Suspended;
                }
            } else if (token.kind == Kind::Fill) {
                set32(c.r[10], c.r[10].w[0] + 1u);
                c.r[14].d[0] = ld8(c.r[10].w[0]);
                set32(c.r[10], c.r[10].w[0] + 1u);
                c.budget -= 5;
                c.r[13].d[0] = 0;
                if (c.r[12].d[0] && fill_run(c, false)) return Result::Suspended;
            } else {
                set32(c.r[15], c.r[15].w[0] << 4);
                c.r[14].d[0] = ld8(c.r[10].w[0] + 1u);
                set32(c.r[14], c.r[14].w[0] >> 4);
                set32(c.r[15], c.r[15].w[0] + c.r[14].w[0]);
                set32(c.r[14], c.r[11].w[0] - c.r[15].w[0]);
                // The original consumes this byte twice. Mapped reads and an
                // aliased destination must retain both observations.
                c.r[15].d[0] = ld8(c.r[10].w[0] + 1u);
                c.r[12].d[0] = c.r[15].d[0] & 15u;
                set32(c.r[10], c.r[10].w[0] + 2u);
                c.budget -= 10;
                c.r[13].d[0] = 0;
                if (c.r[12].d[0]) {
                    c.r[15].d[0] = ld8(c.r[14].w[0]);
                    --c.budget;
                    if (copy_run(c, true)) return Result::Suspended;
                }
            }
        }
        finish_token = false;
        set32(c.r[9], c.r[9].w[0] >> 2);
        c.budget -= 3;
        set32(c.r[7], c.r[7].w[0] + 1u);
        if (!c.r[9].d[0]) {
            c.r[9].d[0] = 192;
            set32(c.r[8], c.r[8].w[0] + 1u);
            c.budget -= 2;
        }
        // Reload, rather than cache, the descriptor: legal aliases can change
        // it while a token is copied. Signed division truncates toward zero.
        const auto bits = static_cast<std::int32_t>(ld32(c.r[4].w[0] + 12u));
        c.r[14].d[0] = bits < 0;
        c.r[15].d[0] = c.r[7].sd[0] < bits / 2;
        c.budget -= 7;
        if (!c.r[15].d[0]) return Result::Complete;
        c.r[15].d[0] = ld8(c.r[8].w[0]);
        if (suspend(c, Continuation::Token)) return Result::Suspended;
    }
}

}
