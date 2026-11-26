#include "../native/at1_text_renderer.hpp"
// Warm-input component cost of the production encoder, including its temporary
// allocation/free. This is neither a GPU benchmark nor a game-frame benchmark.
#include "at1_native_ui.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace at1::native_ui;
std::map<char32_t, Glyph> glyphs;
bool raster(char32_t c, Glyph &g) {
    const auto it = glyphs.find(c);
    if (it == glyphs.end()) return false;
    g = it->second; return true;
}
unsigned word(std::ifstream &f) {
    std::array<unsigned char, 4> bytes{};
    f.read(reinterpret_cast<char *>(bytes.data()), 4);
    if (!f) throw std::runtime_error("truncated benchmark input");
    return bytes[0] | unsigned(bytes[1]) << 8 | unsigned(bytes[2]) << 16 | unsigned(bytes[3]) << 24;
}
}
int main(int argc, char **argv) {
  try {
    using namespace at1::native_ui;
    if (argc != 6) throw std::runtime_error("usage: stream-bench <atlas|rgba> <file> <width> <height> <density>");
    Canvas c{0, 0, unsigned(std::stoul(argv[3])), unsigned(std::stoul(argv[4])), {}, unsigned(std::stoul(argv[5]))};
    if (c.width > 432 || c.height > 268 || (c.raster_scale != 1 && c.raster_scale != 2 && c.raster_scale != 4))
        throw std::runtime_error("invalid benchmark geometry");
    c.rgba.resize(std::size_t(c.width) * c.height * c.raster_scale * c.raster_scale);
    std::ifstream f(argv[2], std::ios::binary);
    if (!f) throw std::runtime_error("missing benchmark input");
    if (std::string(argv[1]) == "atlas") {
        const auto count = word(f);
        if (count != 161 || c.width != 432 || c.height != 268) throw std::runtime_error("unexpected PC atlas");
        for (unsigned i = 0; i < count; ++i) {
            const auto scalar = word(f), advance = word(f);
            Glyph g{}; g.advance = int(advance);
            f.read(reinterpret_cast<char *>(g.alpha4.data()), g.alpha4.size());
            if (!f || !advance || advance > 24 || !glyphs.emplace(char32_t(scalar), g).second)
                throw std::runtime_error("invalid PC atlas glyph");
        }
        const std::u32string_view lines[] = {
            U"Настройки ПК", U"> Разрешение: 1920 x 1080", U"  Полный экран: выкл.",
            U"  Частота показа: 240", U"  Курсор: авто", U"  Масштаб (перезапуск): 4",
            U"  Применить / проверить", U"  Назад / отмена", U"",
        };
        std::vector<Quad> quads;
        for (unsigned i = 0; i < std::size(lines); ++i)
            if (!at1::text_renderer::line(lines[i], 12, i == 0 ? 6 : i == 8 ? 250 : 14 + i * 28, raster, quads))
                throw std::runtime_error("production PC line did not fit");
        if (!at1::text_renderer::paint(quads, 128, c)) throw std::runtime_error("production PC paint refused");
    } else if (std::string(argv[1]) == "rgba") {
        for (auto &p : c.rgba) p = word(f);
    } else throw std::runtime_error("unknown input format");
    if (f.peek() != std::ifstream::traits_type::eof()) throw std::runtime_error("extra benchmark input");
    PixelStream prepared;
    if (!make_pixel_stream(c, prepared)) throw std::runtime_error("sample has no compact payload");
    std::vector<double> times;
    std::uint64_t checksum = 0;
    constexpr unsigned batches = 31, repetitions = 16;
    for (unsigned batch = 0; batch < batches + 3; ++batch) {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned iteration = 0; iteration < repetitions; ++iteration) {
            PixelStream stream;
            if (!make_pixel_stream(c, stream)) throw std::runtime_error("encoder changed outcome");
            checksum += stream.words.size() + stream.count;
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }
        const auto elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        if (batch >= 3) times.push_back(elapsed / repetitions);
    }
    std::sort(times.begin(), times.end());
    std::cout << "{\"width\":" << c.width << ",\"height\":" << c.height
              << ",\"density\":" << c.raster_scale << ",\"dense_bytes\":" << c.rgba.size() * 4
              << ",\"stream_bytes\":" << prepared.words.size() * 4
              << ",\"logical_pixels\":" << c.width * c.height << ",\"active_pixels\":" << prepared.count
              << ",\"encoder_median_us\":" << times[times.size() / 2]
              << ",\"encoder_min_us\":" << times.front() << ",\"encoder_max_us\":" << times.back()
              << ",\"batches\":" << batches << ",\"repetitions\":" << repetitions
              << ",\"checksum\":" << checksum << "}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
