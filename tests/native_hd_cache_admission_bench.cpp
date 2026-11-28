// Optional Linux CPU benchmark: one refused production Consumer lookup.
// /proc/self/io rchar counts bytes returned by reads (including filebuf
// prefetch), not physical storage I/O. The before snapshot's own read is
// subtracted. RSS is measured externally for the whole fresh process.
#include "at1_hd_textures.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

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
    Consumer c([](auto,auto bp,auto,auto x,auto y){return Location{bp*64+y*16+x,0,~0u};},
        resident_groups*payload_bytes);
    c.configure(root.string());
    const std::uint32_t rec[11]={256,1,0,0,0,4,0,16,0,0,32};
    std::array<std::uint8_t,64> bytes{};
    const Request req{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0,0,0,false};
    const auto upload=[&](unsigned i){bytes[0]=i;c.upload(rec,bytes);};
    for(unsigned i=0;i<textures;++i) {
        upload(i);
        std::string key;
        c.lookup(req,&key);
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
    upload(0);auto first=c.lookup(req);
    upload(2);auto alias=c.lookup(req);
    require(first && alias && first!=alias && first->blocks.data()==alias->blocks.data() && c.stats().cachebytes==payload_bytes);
    std::weak_ptr<const Image> old_first=first,old_alias=alias;
    first.reset();alias.reset();
    upload(1);auto pin=c.lookup(req);require(pin && pin->blocks[0]==1);
    const auto t0=std::chrono::steady_clock::now();
    for(unsigned r=0;r<rounds;++r) {
        for(unsigned i=3;i<textures;++i) {
            upload(i);
            auto image=c.lookup(req);
            require(image && image->blocks[0]==i && c.stats().cachebytes<=resident_groups*payload_bytes);
        }
        upload(1);require(c.lookup(req)==pin);
    }
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    require(old_first.expired() && old_alias.expired());
    upload(0);auto reloaded=c.lookup(req);
    upload(2);auto alias_reload=c.lookup(req);
    require(reloaded && alias_reload && reloaded->blocks.data()==alias_reload->blocks.data());
    require(c.stats().load==3+rounds*(textures-3)+2 && !c.stats().cache_pressure &&
        c.stats().cachebytes==resident_groups*payload_bytes &&
        c.stats().evict==c.stats().load-(resident_groups+1));
    std::printf("DDS turnover: %llu loads, %llu evictions, %zu bytes, %.3f ms\n",
        static_cast<unsigned long long>(c.stats().load),static_cast<unsigned long long>(c.stats().evict),
        c.stats().cachebytes,ms);
}
int main(int argc, char **argv) {
    try {
        require(argc == 3);
        if (std::string(argv[1]) == "churn") { churn(std::filesystem::absolute(argv[2])); return 0; }
        const bool budget = std::string(argv[1]) == "budget", pinned = std::string(argv[1]) == "pinned";
        require(budget || pinned);
        const Path root = std::filesystem::absolute(argv[2]); require(std::filesystem::create_directory(root));
        const auto dummy = root / "1-00000000.dds"; make(dummy, 4, 1);
        Consumer consumer([](auto, auto bp, auto, auto x, auto y) { return Location{bp * 64 + y * 16 + x, 0, ~0u}; },
                          budget ? 8u << 20 : 16u << 20);
        const std::uint32_t rec[11] = {256, 1, 0, 0, 0, 4, 0, 16, 0, 0, 32};
        std::array<std::uint8_t, 64> bytes{};
        Request request{256u | (1ull << 14) | (2ull << 26) | (2ull << 30), 0, 0, 0, false};
        consumer.configure(root.string()); consumer.upload(rec, bytes);
        std::string key; consumer.lookup(request, &key); require(!key.empty());
        std::string small_key;
        if (pinned) {
            bytes[0] = 1; consumer.upload(rec, bytes); consumer.lookup(request, &small_key);
            require(!small_key.empty() && small_key != key);
        }
        std::filesystem::remove(dummy); make(root / (key + ".dds"), 4096, 13);
        if (pinned) make(root / (small_key + ".dds"), 4, 1);
        consumer.configure(root.string());
        std::shared_ptr<const Image> owner;
        if (pinned) { consumer.upload(rec, bytes); owner = consumer.lookup(request); require(bool(owner)); bytes[0] = 0; }
        consumer.upload(rec, bytes);
        const auto before = io_snapshot(); const auto image = consumer.lookup(request); const auto after = io_snapshot();
        const auto &stats = consumer.stats();
        require(!image && stats.bad_dds == 0);
        require(budget ? stats.over_budget == 1 && stats.cachebytes == 0 : stats.cache_pressure == 1 && stats.cachebytes == 16);
        require(after.first >= before.first + before.second);
        std::printf("{\"mode\":\"%s\",\"payload_bytes\":0,\"cache_bytes\":%zu,\"bad_dds\":%llu,\"over_budget\":%llu,\"cache_pressure\":%llu,"
                    "\"rchar_before\":%llu,\"snapshot_read_bytes\":%zu,\"rchar_after\":%llu,\"read_syscall_bytes\":%llu}\n",
                    argv[1], stats.cachebytes, (unsigned long long)stats.bad_dds, (unsigned long long)stats.over_budget,
                    (unsigned long long)stats.cache_pressure, (unsigned long long)before.first, before.second,
                    (unsigned long long)after.first, (unsigned long long)(after.first - before.first - before.second));
        return 0;
    } catch (const std::exception &error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
