#include "at1_game_data_layout.hpp"
#include "at1_native_lzr.hpp"
#if __has_include("ps2/native_adx.hpp")
#include "ps2/native_adx.hpp"
#else // historical benchmark checkout predating Core extraction
#include "native_adx.hpp"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void events(const char *path, std::ostream &witness) {
    ps2::at1::data::Layout layout;
    std::vector<std::string> names;
    for (unsigned i = 0; i < 976; ++i) names.emplace_back("Event/" + std::to_string(i) + ".evd");
    std::string why;
    auto start = Clock::now();
    if (!layout.open(path, why)) throw std::runtime_error(why);
    std::cout << "rpk_mount_ms " << elapsed(start) << '\n';
    std::vector<std::uint8_t> published(4u << 20);
    std::size_t bytes = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const int repeats = pass ? 15 : 1;
        start = Clock::now();
        for (int i = 0; i < repeats; ++i) {
            bytes = 0;
            for (const auto &name : names) {
                auto event = layout.named_resource(name, 1u << 20);
                if (!event || !event->size() || event->size() > published.size() - bytes)
                    throw std::runtime_error("unexpected event extent");
                std::memcpy(published.data() + bytes, event->data(), event->size());
                bytes += event->size();
            }
        }
        std::cout << (pass ? "rpk_warm_ms " : "rpk_cold_ms ") << elapsed(start) / repeats << '\n';
        witness.write(reinterpret_cast<const char *>(published.data()), bytes);
    }
}

void compressed_resources(const char *layout_path, const char *roster, std::ostream &witness) {
    std::ifstream names_file(roster);
    std::vector<std::string> names;
    for (std::string name; std::getline(names_file, name);) names.push_back(name);
    if (!names_file.eof() || names.empty()) throw std::runtime_error("missing LZR roster");

    ps2::at1::data::Layout layout;
    std::string why;
    if (!layout.open(layout_path, why)) throw std::runtime_error(why);
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<std::vector<std::uint8_t>> decoded;
        decoded.reserve(names.size());
        const auto start = Clock::now();
        for (const auto &name : names) {
            const auto encoded = layout.named_resource(name, 128u << 20);
            if (!encoded) throw std::runtime_error("missing LZR resource: " + name);
            decoded.push_back(ps2::at1_native_lzr::decode(*encoded, 128u << 20));
        }
        std::cout << (pass ? "rpk_lzr_warm_ms " : "rpk_lzr_cold_ms ") << elapsed(start) << '\n';
        // Witness serialization follows publication of all decoded resources.
        for (const auto &asset : decoded) {
            const std::uint64_t length = asset.size();
            witness.write(reinterpret_cast<const char *>(&length), sizeof(length));
            witness.write(reinterpret_cast<const char *>(asset.data()), asset.size());
        }
    }
}

void stereo(const char *path, std::ostream &witness) {
    using namespace ps2::iop::native_adx;
    std::ifstream input(path, std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
    // Build the identical PCM workload against the old copying and current
    // window-based Source signatures; both adapters expose these same bytes.
    Source source{bytes.size(), [&](std::uint64_t offset, auto request) {
        if constexpr (std::is_integral_v<decltype(request)>) {
            return std::span(bytes).subspan(offset);
        } else {
            if (offset > bytes.size() || request.size() > bytes.size() - offset) return false;
            std::copy_n(bytes.data() + offset, request.size(), request.data());
            return true;
        }
    }};
    std::array<std::int16_t, 8192> pcm;
    const auto start = Clock::now();
    for (unsigned i = 0; i < 60; ++i) {
        Decoder decoder;
        if (!decoder.open(source)) throw std::runtime_error(decoder.error());
        const bool loop = i % 3 != 0;
        decoder.set_looping(loop);
        const auto frames = loop ? 2 * decoder.header().samples + 19 : decoder.header().samples;
        unsigned pos = i % 3 == 2 ? 39 : 0;
        if (pos && !decoder.seek_playback(pos)) throw std::runtime_error("seek failed");
        while (pos < frames) {
            const auto chunk = i < 6 ? 1u + pos % 97u : 4096u;
            const auto count = std::min(chunk, frames - pos);
            if (decoder.render(std::span(pcm).first(count * 2)) != count)
                throw std::runtime_error("short stereo read");
            if (i < 6) witness.write(reinterpret_cast<const char *>(pcm.data()), 4 * count);
            pos += count;
        }
    }
    std::cout << "stereo_ms " << elapsed(start) << '\n';
    const auto seek_start = Clock::now();
    for (unsigned i = 0; i < 120; ++i) {
        Decoder decoder;
        if (!decoder.open(source)) throw std::runtime_error(decoder.error());
        const auto samples = decoder.header().samples;
        const bool loop = decoder.header().has_loop && i % 2;
        decoder.set_looping(loop);
        const auto target = std::uint64_t(samples) * ((i * 17) % 97) / 97 + (loop ? samples * 2ull : 0);
        if (!decoder.seek_playback(target) || decoder.rendered_frames() != target)
            throw std::runtime_error("retail restore seek failed");
        const auto frames = decoder.render(std::span(pcm).first(512));
        if (frames != 256) throw std::runtime_error("short seek witness");
        witness.write(reinterpret_cast<const char *>(pcm.data()), frames * 4);
    }
    std::cout << "stereo_seek_ms " << elapsed(seek_start) << '\n';
}
}

int main(int argc, char **argv) {
    if (argc != 4 && argc != 5) return 2;
    std::ofstream witness(argv[3], std::ios::binary);
    witness.exceptions(std::ios::badbit | std::ios::failbit);
    events(argv[1], witness);
    if (argc == 5) compressed_resources(argv[1], argv[4], witness);
    stereo(argv[2], witness);
}
