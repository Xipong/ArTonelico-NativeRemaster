// Standalone production Consumer microbenchmark. No GPU/game FPS claim.
// An allocation counter is enabled only during the measured lookup loop.
#include "at1_hd_textures.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <stdexcept>
#include <string_view>

namespace {
bool count_allocations=false;
std::size_t allocations=0;
}
[[gnu::noinline]] void *operator new(std::size_t size) {
    if (count_allocations) ++allocations;
    if (auto *p=std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
[[gnu::noinline]] void *operator new[](std::size_t size) { return ::operator new(size); }
// Keep replacements out of line: GCC otherwise diagnoses the intentional
// malloc/free implementation of the benchmark allocator as a mismatched pair.
[[gnu::noinline]] void operator delete(void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void *p,std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p,std::size_t) noexcept { std::free(p); }

namespace {
using Bytes=std::vector<std::uint8_t>;
void put(Bytes &b,std::size_t at,std::uint32_t value) {
    for (unsigned i=0;i<4;++i) b[at+i]=std::uint8_t(value>>(8*i));
}
void save(const std::filesystem::path &path) {
    Bytes dds(144);
    put(dds,0,0x20534444); put(dds,4,124); put(dds,8,0x81007);
    put(dds,12,4); put(dds,16,4); put(dds,20,16);
    put(dds,76,32); put(dds,80,4); put(dds,84,0x35545844); put(dds,108,0x1000);
    put(dds,128,0x12345678); put(dds,136,0x07e0f800);
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char *>(dds.data()),dds.size());
    if (!out) throw std::runtime_error("cannot write isolated benchmark DDS");
}
}
int main(int argc,char **argv) {
    try {
        const bool indexed=argc==4 && std::string_view(argv[3])=="--indexed-churn";
        if (argc!=3 && !indexed)
            throw std::runtime_error("usage: hd-lookup-bench FRESH_DIRECTORY ITERATIONS [--indexed-churn]");
        const std::filesystem::path root=std::filesystem::absolute(argv[1]);
        const auto iterations=std::stoull(argv[2]);
        if (!iterations || iterations>100000000 || !std::filesystem::create_directory(root))
            throw std::runtime_error("fresh directory and 1..100000000 iterations required");
        save(root/"1-00000000.dds");
        at1::hd::Consumer consumer([](auto psm,auto bp,auto,auto x,auto y) {
            if (psm==0x1b) return at1::hd::Location{bp*64+y*16+x,24,0xffu};
            return at1::hd::Location{bp*64+y*16+x,0,~0u};
        });
        const unsigned psm=indexed?0x1b:0, side=indexed?8:4, exp=indexed?3:2;
        const std::uint32_t rec[11]={256,1,psm,0,0,side,0,side*side,0,0,indexed?8u:32u};
        const std::uint32_t clut[11]={512,1,0,0,0,16,0,256,0,0,32};
        const std::uint32_t load[10]={0,1,512,0,0,0,1,0,0,0};
        const std::uint32_t foreign[10]={2,2,512,0,0,0,0,0,0,0};
        Bytes source(64);
        for (unsigned i=0;i<source.size();++i) source[i]=std::uint8_t(i+17);
        Bytes colors(1024);
        for (unsigned i=0;i<colors.size();++i) colors[i]=std::uint8_t(i/256+i*17);
        const at1::hd::Request request{256u|(1ull<<14)|(std::uint64_t(psm)<<20)|(std::uint64_t(exp)<<26)|
                                     (std::uint64_t(exp)<<30),0x1280000011ull,0,1,false};
        const auto feed=[&] {
            consumer.configure(root.string()); consumer.upload(rec,source);
            if (indexed) { consumer.upload(clut,colors); consumer.palette_load(load); }
        };
        feed();
        std::string key; consumer.lookup(request,&key);
        if (key.empty()) throw std::runtime_error("missing coherent benchmark key");
        save(root/(key+".dds"));
        feed();
        if (!consumer.lookup(request)) throw std::runtime_error("missing benchmark replacement");
        const auto lookup=[&] {
            // An unrelated palette load advances the shadow revision without
            // changing this indexed texture. The lookup must rebuild its key.
            if (indexed) consumer.palette_load(foreign);
            return consumer.lookup(request);
        };
        for (unsigned i=0;i<10000;++i) lookup();
        allocations=0; count_allocations=true;
        const auto started=std::chrono::steady_clock::now();
        std::uint64_t checksum=0;
        for (std::uint64_t i=0;i<iterations;++i) {
            const auto image=lookup();
            if (image) checksum+=image->blocks[0];
        }
        const auto elapsed=std::chrono::steady_clock::now()-started;
        count_allocations=false;
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        if (checksum!=iterations*std::uint64_t(0x12345678) || consumer.stats().load!=1)
            throw std::runtime_error("benchmark lost replacement or reloaded cached bytes");
        std::printf("{\"scenario\":\"%s\",\"iterations\":%llu,\"elapsed_ns\":%lld,\"ns_per_lookup\":%.3f,\"allocations\":%zu,\"checksum\":%llu,\"key\":\"%s\"}\n",
            indexed?"T8H_256_CLUT_with_unrelated_CLUT_load":"CT32_warm_hit",
            static_cast<unsigned long long>(iterations),static_cast<long long>(ns),
            double(ns)/double(iterations),allocations,static_cast<unsigned long long>(checksum),key.c_str());
        return 0;
    } catch (const std::exception &e) {
        count_allocations=false;
        std::fprintf(stderr,"HD_LOOKUP_BENCH FAIL %s\n",e.what()); return 1;
    }
}
