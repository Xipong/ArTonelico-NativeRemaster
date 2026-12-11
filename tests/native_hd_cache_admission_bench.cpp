// Optional Linux CPU benchmark: one refused production Consumer lookup.
// /proc/self/io rchar counts bytes returned by reads (including filebuf
// prefetch), not physical storage I/O. The before snapshot's own read is
// subtracted. RSS is measured externally for the whole fresh process.
#include "at1_hd_textures.hpp"
#include "native_image_binding.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

using namespace at1::hd;
using Path = std::filesystem::path;
void require(bool ok) { if (!ok) throw std::runtime_error("cache-admission benchmark fixture failed"); }
std::pair<std::uint64_t, std::size_t> io_snapshot() {
    std::ifstream file("/proc/self/io");
    std::ostringstream text; text << file.rdbuf();
    const auto data = text.str();
    require(data.starts_with("rchar: "));
    return {std::stoull(data.substr(7)), data.size()};
}
void make(const Path &path, unsigned side, unsigned levels) {
    std::array<std::uint32_t, 32> h{};
    h[0] = 0x20534444; h[1] = 124; h[2] = 0x81007 | (levels > 1 ? 0x20000 : 0);
    h[3] = h[4] = side; h[5] = ((side + 3) / 4) * ((side + 3) / 4) * 16; h[7] = levels > 1 ? levels : 0;
    h[19] = 32; h[20] = 4; h[21] = 0x35545844; h[27] = levels > 1 ? 0x401008 : 0x1000;
    std::size_t total = 128;
    for (unsigned i = 0, s = side; i < levels; ++i, s = std::max(1u, s / 2))
        total += std::size_t((s + 3) / 4) * ((s + 3) / 4) * 16;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(h.data()), 128);
    file.seekp(static_cast<std::streamoff>(total) - 1); file.put(0); require(bool(file));
}
// Exercise the actual CPU replacement owner under repeated turnover. Two
// distinct source keys share payload 0, and payload 1 is pinned externally.
void churn(const Path &root) {
    constexpr unsigned textures=96, rounds=18, resident_groups=8;
    constexpr std::size_t payload_bytes=16;
    require(std::filesystem::create_directory(root));
    const auto dummy=root/"1-00000000.dds";
    make(dummy,4,1);
    Consumer c(resident_groups*payload_bytes);
    ps2::renderer::gpu::hw::native_image::Registry registry;
    ps2::renderer::gpu::hw::native_image::Texture texture;
    texture.width=texture.height=4;
    c.configure(root.string());
    std::array<std::uint8_t,64> bytes{};
    const Request req{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0,0,false};
    const auto upload=[&](unsigned i){bytes[0]=i;texture.images[0]=registry.upload({1,0,0},{4,4,0},bytes);};
    for(unsigned i=0;i<textures;++i) {
        upload(i);
        std::string key;
        c.lookup_native(req,texture,&key);
        require(!key.empty());
        const auto p=root/(key+".dds");
        require(!std::filesystem::exists(p));
        make(p,4,1);
        std::fstream file(p,std::ios::in|std::ios::out|std::ios::binary);
        file.seekp(128);
        const char value=i==2?0:static_cast<char>(i);
        file.put(value);
        require(bool(file));
    }
    std::filesystem::remove(dummy);
    c.configure(root.string());
    upload(0);auto first=c.lookup_native(req,texture);
    upload(2);auto alias=c.lookup_native(req,texture);
    require(first && alias && std::ranges::equal(first->blocks,alias->blocks) && c.stats().cachebytes<=resident_groups*payload_bytes);
    first.reset();alias.reset();
    upload(1);auto pin=c.lookup_native(req,texture);require(pin && pin->blocks[0]==1);
    const auto t0=std::chrono::steady_clock::now();
    for(unsigned r=0;r<rounds;++r) {
        for(unsigned i=3;i<textures;++i) {
            upload(i);
            auto image=c.lookup_native(req,texture);
            require(image && image->blocks[0]==i && c.stats().cachebytes<=resident_groups*payload_bytes);
        }
        upload(1);const auto kept=c.lookup_native(req,texture);require(kept && kept->blocks[0]==1 && pin->blocks[0]==1);
    }
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    upload(0);auto reloaded=c.lookup_native(req,texture);
    upload(2);auto alias_reload=c.lookup_native(req,texture);
    require(reloaded && alias_reload && std::ranges::equal(reloaded->blocks,alias_reload->blocks));
    require(c.stats().cachebytes<=resident_groups*payload_bytes);
    std::printf("DDS turnover: %llu loads, %llu evictions, %zu bytes, %.3f ms\n",
        static_cast<unsigned long long>(c.stats().load),static_cast<unsigned long long>(c.stats().evict),
        c.stats().cachebytes,ms);
}
// One 128x128 BC3 arrival replaces 1024 distinct 4x4 blocks. Time only
// the production lookup, including reading and admitting that last DDS.
void batch(const Path &root) {
    constexpr unsigned count=1024, side=128;
    require(std::filesystem::create_directory(root));
    const auto dummy=root/"1-00000000.dds";
    make(dummy,4,1);
    Consumer consumer(side*side);
    consumer.configure(root.string());
    namespace image=ps2::renderer::gpu::hw::native_image;
    image::Registry registry;
    const Request req{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0,0,false};
    std::vector<image::Texture> inputs(count+1);
    for (unsigned i=0;i<=count;++i) {
        std::array<std::uint8_t,64> bytes{};
        bytes[0]=i&255;bytes[1]=i>>8;
        auto &texture=inputs[i];
        texture.width=texture.height=4;
        texture.images[0]=registry.upload({i+1},{4,4,0},bytes);
        std::string key;
        consumer.lookup_native(req,texture,&key);
        require(!key.empty());
        const auto path=root/(key+".dds");
        make(path,i<count ? 4 : side,1);
        std::fstream file(path,std::ios::in|std::ios::out|std::ios::binary);
        file.seekp(128);
        file.write(reinterpret_cast<const char *>(bytes.data()),2);
        require(bool(file));
    }
    std::filesystem::remove(dummy);
    consumer.configure(root.string());
    for (unsigned i=0;i<count;++i) {
        const auto small=consumer.lookup_native(req,inputs[i]);
        require(small && small->blocks[0]==i);
    }
    require(consumer.stats().cachebytes==side*side && !consumer.stats().evict);
    const auto start=std::chrono::steady_clock::now();
    const auto large=consumer.lookup_native(req,inputs.back());
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    require(large && large->blocks[0]==count && consumer.stats().evict==count &&
            consumer.stats().cachebytes==side*side);
    std::printf("DDS batch: %u evictions, %zu bytes, %.4f ms\n",count,consumer.stats().cachebytes,ms);
}
int main(int argc, char **argv) {
    try {
        require(argc == 3);
        if (std::string(argv[1]) == "batch") { batch(std::filesystem::absolute(argv[2])); return 0; }
        if (std::string(argv[1]) == "churn") { churn(std::filesystem::absolute(argv[2])); return 0; }
        const bool budget = std::string(argv[1]) == "budget", pinned = std::string(argv[1]) == "pinned";
        require(budget || pinned);
        const Path root = std::filesystem::absolute(argv[2]); require(std::filesystem::create_directory(root));
        const auto dummy = root / "1-00000000.dds"; make(dummy, 4, 1);
        Consumer consumer(budget ? 8u << 20 : 16u << 20);
        ps2::renderer::gpu::hw::native_image::Registry registry;
        ps2::renderer::gpu::hw::native_image::Texture texture;
        texture.width=texture.height=4;
        std::array<std::uint8_t, 64> bytes{};
        Request request{256u | (1ull << 14) | (2ull << 26) | (2ull << 30), 0, 0, false};
        consumer.configure(root.string()); texture.images[0]=registry.upload({1,0,0},{4,4,0},bytes);
        std::string key; consumer.lookup_native(request,texture, &key); require(!key.empty());
        std::string small_key;
        if (pinned) {
            bytes[0] = 1; texture.images[0]=registry.upload({1,0,0},{4,4,0},bytes); consumer.lookup_native(request,texture, &small_key);
            require(!small_key.empty() && small_key != key);
        }
        std::filesystem::remove(dummy); make(root / (key + ".dds"), 4096, 13);
        if (pinned) make(root / (small_key + ".dds"), 4, 1);
        consumer.configure(root.string());
        std::shared_ptr<const Image> owner;
        if (pinned) { texture.images[0]=registry.upload({1,0,0},{4,4,0},bytes); owner = consumer.lookup_native(request,texture); require(bool(owner)); bytes[0] = 0; }
        texture.images[0]=registry.upload({1,0,0},{4,4,0},bytes);
        const auto before = io_snapshot(); const auto image = consumer.lookup_native(request,texture); const auto after = io_snapshot();
        const auto &stats = consumer.stats();
        require(!image && stats.bad_dds == 0);
        require(stats.cachebytes <= (budget ? 8u << 20 : 16u << 20));
        if (owner) require(owner->width==4 && owner->height==4 && owner->blocks.size()==4);
        require(after.first >= before.first + before.second);
        std::printf("{\"mode\":\"%s\",\"payload_bytes\":0,\"cache_bytes\":%zu,\"bad_dds\":%llu,\"over_budget\":%llu,\"cache_pressure\":%llu,"
                    "\"rchar_before\":%llu,\"snapshot_read_bytes\":%zu,\"rchar_after\":%llu,\"read_syscall_bytes\":%llu}\n",
                    argv[1], stats.cachebytes, (unsigned long long)stats.bad_dds, (unsigned long long)stats.over_budget,
                    (unsigned long long)stats.cache_pressure, (unsigned long long)before.first, before.second,
                    (unsigned long long)after.first, (unsigned long long)(after.first - before.first - before.second));
        return 0;
    } catch (const std::exception &error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
