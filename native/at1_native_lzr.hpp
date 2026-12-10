#pragma once

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_lzr {

// These values are the original serialized continuation PCs. No host decoder
// state survives a call, including a suspended, partially copied token.
enum class Continuation : unsigned {
    Token = 0x1037f0, LiteralRun = 0x1038c8, FillRun = 0x103900,
    FillStored = 0x103904, ReferenceRun = 0x10394c,
};
enum class Result { Complete, Diagnostic, Suspended };

// Own every token and inner-loop continuation. Memory operations retain the
// existing MMIO routing; the original caller owns allocation, prologue,
// error reporting and epilogue. Suspended already publishes pc | kUnwind.
Result decode(Cpu &c, Continuation from);
// Select the retained diagnostic/epilogue, or leave an already published yield.
unsigned run(Cpu &c, Continuation from);
inline bool allocation_failed(unsigned pointer) { return pointer == 0; }

namespace detail {
inline std::uint32_t word(const std::uint8_t *p) noexcept {
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}
struct Token {
    std::uint16_t count, distance, consumed;
    std::uint8_t mode, value;
};

inline std::optional<Token> read_token(unsigned mode, std::span<const std::uint8_t> payload,
                                std::size_t written, std::size_t room) noexcept {
    if (payload.size() < (mode < 2 ? 1u : 2u)) return {};
    Token token{};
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

inline void write_token(const Token &token, const std::uint8_t *source, std::uint8_t *out, std::size_t remaining) noexcept {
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
        if (token.distance >= 16 && remaining >= 16) {
            // Only a complete, private output span can absorb the unused tail.
            // Future references never use a byte before its token produces it.
            std::memcpy(out, out - token.distance, 16);
        } else if (token.distance == 1) {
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
} // namespace detail

inline std::vector<std::uint8_t> decode(std::span<const std::uint8_t> source, std::size_t maximum_size) {
    if (source.size() < 16 || std::memcmp(source.data(), "LZR\0", 4))
        throw std::runtime_error("Invalid resource LZR header");
    const std::uint64_t bits = detail::word(source.data() + 4);
    const auto flag_bytes = (bits + 7) / 8;
    const auto body_bytes = detail::word(source.data() + 8);
    const auto size = detail::word(source.data() + 12);
    if ((bits & 1u) || size > maximum_size || 16 + flag_bytes + body_bytes != source.size())
        throw std::runtime_error("Invalid resource LZR sizes");
    auto encoded = source.subspan(16 + flag_bytes);
    std::vector<std::uint8_t> decoded(size);
    std::size_t written = 0;
    const auto flags = source.subspan(16, flag_bytes);
    const auto tokens = static_cast<std::size_t>(bits/2);
    for (std::size_t index = 0; index < tokens;) {
        const auto first = flags.begin()+index/4;
        if (*first == 0) {
            // A group with four literal modes is contiguous in both streams.
            const auto end = std::find_if(first, flags.end(), [](auto v) { return v != 0; });
            const auto count = std::min(tokens-index, static_cast<std::size_t>(end-first)*4);
            if (count > encoded.size() || count > size-written)
                throw std::runtime_error("Invalid resource LZR literal extent");
            std::memcpy(decoded.data()+written, encoded.data(), count);
            encoded = encoded.subspan(count);
            written += count;
            index += count;
            continue;
        }
        const auto next = std::find(first, flags.end(), 0);
        const auto end = std::min(tokens, static_cast<std::size_t>(next-flags.begin())*4);
        for (; index < end; ++index) {
            const auto mode = (flags[index/4] >> (6 - 2*(index & 3))) & 3u;
            const auto token = detail::read_token(mode, encoded, written, size-written);
            if (!token) throw std::runtime_error("Invalid resource LZR token");
            if (token->count) detail::write_token(*token, encoded.data(), decoded.data()+written, size-written);
            encoded = encoded.subspan(token->consumed);
            written += token->count;
        }
    }
    if (written != size || !encoded.empty())
        throw std::runtime_error("Resource LZR did not consume its complete span");
    return decoded;
}

// Optional bounded batching inside the native engine. A refusal leaves this
// token boundary unchanged (possibly after earlier complete tokens), and the
// general native path handles it. Exposed for the transaction/guard tests.
bool decode_tokens(Cpu &c) noexcept;

}
