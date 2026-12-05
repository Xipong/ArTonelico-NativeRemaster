// Link against each revision's at1_hd_textures.cpp and pass a separate,
// empty fixture directory. Exercise the same public snapshot API on both.
#include "native_hd_fixture.hpp"

#include <ctime>
#include <random>

int main(int argc, char** argv) {
    using namespace hdtest;
    using at1::hd::TextureRect;
    if (argc != 2) return 1;
    const std::filesystem::path root = std::filesystem::absolute(argv[1]);
    std::filesystem::create_directories(root);
    check(std::filesystem::is_empty(root), "benchmark requires an empty fixture directory");
    for (unsigned format = 1; format <= 3; ++format) {
        const auto pack = root / std::to_string(format);
        std::filesystem::create_directories(pack);
        save(pack / "1-00000000.dds", dds(4, 4));
        at1::hd::Consumer consumer;
        consumer.configure(pack.string());
        owned::Registry registry;
        auto r = request(PSMCT32, 10, 9);
        const auto texture = image(registry, r, Pixels(1024 * 512, 0x80aabbcc));
        std::string key;
        consumer.lookup_native(r, texture, &key);
        check(!key.empty(), "missing DDS lookup key");
        auto data = dds(1024, 512, format);
        std::mt19937 random(808712 + format);
        for (std::size_t i = 128; i < data.size(); i += 4) put32(data, i, random());
        save(pack / (key + ".dds"), data);
        consumer.configure(pack.string());
        check(bool(consumer.lookup_native(r, texture)), "DDS preload failed");

        const auto run = [&](TextureRect rect, unsigned repetitions) {
            std::uint64_t digest = 0;
            const auto start = std::clock();
            for (unsigned i = 0; i < repetitions; ++i) {
                const auto snapshot = consumer.snapshot_native(r, texture, rect);
                check(snapshot && snapshot->pixels.size() == std::size_t(rect.width) * rect.height, "invalid DDS crop");
                digest = digest * 31 + snapshot->pixels[i % snapshot->pixels.size()];
            }
            const auto ms = 1000.0 * (std::clock() - start) / CLOCKS_PER_SEC;
            std::printf("BC%u %ux%u x%u %.3f ms %016llx\n", format, rect.width, rect.height,
                        repetitions, ms, static_cast<unsigned long long>(digest));
        };
        run({0, 0, 1024, 512}, 12);
        run({7, 3, 67, 25}, 1200);
        run({13, 7, 1, 1}, 3000);
    }
}
