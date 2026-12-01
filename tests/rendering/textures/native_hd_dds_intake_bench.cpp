// Production Consumer cold DDS intake. Tracks requested C++ allocation bytes,
// not RSS, allocator overhead or GPU memory. No game performance claim.
#include "at1_hd_textures.hpp"
#include "native_image_binding.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <stdexcept>

namespace {
bool measuring=false;
std::size_t allocations=0, allocated_bytes=0, live_bytes=0, peak_bytes=0, largest=0;
struct alignas(std::max_align_t) Allocation { std::size_t bytes; bool measured; };
}
[[gnu::noinline]] void *operator new(std::size_t size) {
    if (size>std::size_t(-1)-sizeof(Allocation)) throw std::bad_alloc();
    auto *h=static_cast<Allocation *>(std::malloc(sizeof(Allocation)+(size?size:1)));
    if (!h) throw std::bad_alloc();
    h->bytes=size; h->measured=measuring;
    if (measuring) {
        ++allocations; allocated_bytes+=size; live_bytes+=size;
        peak_bytes=std::max(peak_bytes,live_bytes); largest=std::max(largest,size);
    }
    return h+1;
}
[[gnu::noinline]] void *operator new[](std::size_t size) { return ::operator new(size); }
[[gnu::noinline]] void operator delete(void *p) noexcept {
    if (!p) return;
    auto *h=static_cast<Allocation *>(p)-1;
    if (h->measured) live_bytes-=h->bytes;
    std::free(h);
}
[[gnu::noinline]] void operator delete[](void *p) noexcept { ::operator delete(p); }
[[gnu::noinline]] void operator delete(void *p,std::size_t) noexcept { ::operator delete(p); }
[[gnu::noinline]] void operator delete[](void *p,std::size_t) noexcept { ::operator delete(p); }

namespace {
using Bytes=std::vector<std::uint8_t>;
void put(Bytes &b,std::size_t at,std::uint32_t value) {
    for (unsigned i=0;i<4;++i) b[at+i]=std::uint8_t(value>>(8*i));
}
std::size_t save(const std::filesystem::path &path,unsigned side) {
    const auto levels=unsigned(std::bit_width(side));
    std::size_t size=128;
    for (unsigned i=0,w=side;i<levels;++i,w=std::max(1u,w/2))
        size+=std::size_t((w+3)/4)*((w+3)/4)*16;
    Bytes bytes(size);
    put(bytes,0,0x20534444); put(bytes,4,124); put(bytes,8,0xa1007);
    put(bytes,12,side); put(bytes,16,side); put(bytes,20,((side+3)/4)*((side+3)/4)*16);
    put(bytes,28,levels); put(bytes,76,32); put(bytes,80,4);
    put(bytes,84,0x35545844); put(bytes,108,levels>1?0x401008:0x1000);
    for (std::size_t at=128;at<bytes.size();at+=4) put(bytes,at,0x12340000u+unsigned((at-128)/4));
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()),std::streamsize(bytes.size()));
    if (!out) throw std::runtime_error("cannot write isolated DDS benchmark fixture");
    return size;
}
}
int main(int argc,char **argv) {
    try {
        if (argc!=3) throw std::runtime_error("usage: hd-dds-intake-bench FRESH_DIRECTORY SIDE");
        const std::filesystem::path root=std::filesystem::absolute(argv[1]);
        const auto side=std::stoul(argv[2]);
        if (!side || side>8192 || !std::filesystem::create_directory(root))
            throw std::runtime_error("fresh directory and 1..8192 side required");
        save(root/"1-00000000.dds",4);
        at1::hd::Consumer consumer;
        ps2::renderer::gpu::hw::native_image::Registry registry;
        ps2::renderer::gpu::hw::native_image::Texture texture;
        texture.width=texture.height=4;
        Bytes source(64);
        for (unsigned i=0;i<source.size();++i) source[i]=std::uint8_t(i+17);
        const at1::hd::Request request{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0x1280000011ull,0,false};
        consumer.configure(root.string());
        texture.images[0]=registry.upload({1,0,0},{4,4,0},source);
        std::string key;consumer.lookup_native(request,texture,&key);
        if (key.empty()) throw std::runtime_error("missing coherent DDS benchmark key");
        const auto file_bytes=save(root/(key+".dds"),unsigned(side));
        consumer.configure(root.string());
        texture.images[0]=registry.upload({1,0,0},{4,4,0},source);
        // The fixture was just written, so this measures cold Consumer intake
        // with a warm OS file cache. Source publication allocations are excluded.
        allocations=0;allocated_bytes=0;live_bytes=0;peak_bytes=0;largest=0;
        measuring=true;
        const auto started=std::chrono::steady_clock::now();
        const auto image=consumer.lookup_native(request,texture);
        const auto elapsed=std::chrono::steady_clock::now()-started;
        measuring=false;
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        const auto base_bytes=std::size_t((side+3)/4)*((side+3)/4)*16;
        if (!image || image->blocks.size()*4!=base_bytes || consumer.stats().load!=1 ||
            consumer.stats().cachebytes!=base_bytes || image->key!=key)
            throw std::runtime_error("cold DDS intake lost base payload/key/cache accounting");
        std::uint64_t checksum=0;
        for (std::size_t i=0;i<image->blocks.size();++i) {
            if (image->blocks[i]!=0x12340000u+i) throw std::runtime_error("DDS base payload differs");
            checksum+=image->blocks[i];
        }
        std::printf("{\"side\":%lu,\"mip_levels\":%u,\"file_bytes\":%zu,\"base_bytes\":%zu,\"elapsed_ns\":%lld,\"allocations\":%zu,\"allocated_bytes\":%zu,\"peak_live_bytes\":%zu,\"largest_allocation\":%zu,\"checksum\":%llu,\"key\":\"%s\"}\n",
            side,unsigned(std::bit_width(unsigned(side))),file_bytes,base_bytes,static_cast<long long>(ns),
            allocations,allocated_bytes,peak_bytes,largest,static_cast<unsigned long long>(checksum),key.c_str());
        return 0;
    } catch (const std::exception &e) {
        measuring=false;
        std::fprintf(stderr,"HD_DDS_INTAKE_BENCH FAIL %s\n",e.what()); return 1;
    }
}
