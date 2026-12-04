#include "../../native_hd_fixture.hpp"
#include <fstream>
#include <iterator>
// Produce an exact public DDS key from an owned indexed source and palette.
std::shared_ptr<const at1::hd::Image> consume(const std::vector<std::uint8_t>&bytes,
                                           const std::filesystem::path&root,bool fallback) {
    std::filesystem::create_directories(root);
    hdtest::save(root/"1-00000000.dds",hdtest::dds(4,4));
    at1::hd::Consumer consumer;
    const auto source=hdtest::source(hdtest::PSMT8H,0,0);
    consumer.configure(root.string());
    std::string key;
    consumer.lookup_native(source.request,source.texture,&key);
    if(key.empty()) throw std::runtime_error("owned fixture failed to produce exact lookup key");
    hdtest::save(root/(key+".dds"),bytes);
    consumer.configure(root.string());
    auto image=consumer.lookup_native(source.request,source.texture);
    if(fallback ? bool(image) : !image)
        throw std::runtime_error("public DDS replacement/original-fallback contract failed");
    const auto repeated=consumer.lookup_native(source.request,source.texture);
    if(bool(repeated)!=bool(image) || (image &&
       (repeated->width!=image->width || repeated->height!=image->height || repeated->format!=image->format || repeated->blocks!=image->blocks)))
        throw std::runtime_error("repeated DDS lookup changed replacement bytes");
    return image;
}
int main(int argc, char **argv) {
    try {
        if (argc != 3) throw std::runtime_error("expected a DDS input and RGBA output or --fallback");
        std::ifstream input(argv[1], std::ios::binary);
        if (!input) throw std::runtime_error("cannot open input DDS");
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
        const bool fallback = std::string_view(argv[2]) == "--fallback";
        const auto image = consume(bytes, std::filesystem::current_path() / "consumer", fallback);
        if (fallback) return 0;

        std::ofstream rgba(argv[2], std::ios::binary);
        for (std::uint32_t y = 0; y < image->height; ++y) {
            for (std::uint32_t x = 0; x < image->width; ++x) {
                const auto color = at1::hd::decode_texel(*image, x, y);
                for (unsigned shift : {0u, 8u, 16u, 24u}) rgba.put(static_cast<char>(color >> shift));
            }
        }
        if (!rgba) throw std::runtime_error("cannot write RGBA output");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
