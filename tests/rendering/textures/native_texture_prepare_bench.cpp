// Production CPU preparation benchmark; no Vulkan device or uploads are used.
// Compile this same source against baseline/candidate headers and SDK, then
// alternate executables for each scenario/round. Times are process CPU time.
#include "native_texture_cache.hpp"
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <new>
#include <string_view>

namespace {
bool counting{};
std::uint64_t allocations{},allocated_bytes{},checksum{};
}
void *operator new(std::size_t count) {
    if(counting) {++allocations;allocated_bytes+=count;}
    if(auto *p=std::malloc(count ? count : 1))return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t count) {return ::operator new(count);}
[[gnu::noinline]] void operator delete(void *p) noexcept {std::free(p);}
void operator delete[](void *p) noexcept {::operator delete(p);}
void operator delete(void *p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void *p,std::size_t) noexcept {::operator delete(p);}

void preparation_work(const ps2::renderer::gpu::hw::TextureDecoder::PreparationWork &work) {
    std::printf(",\"recipes\":%llu,\"recipe_hits\":%llu,\"recipe_bytes\":%llu,\"recipe_evictions\":%llu"
                ",\"palette_entries\":%llu,\"palette_programs\":%llu,\"palette_hits\":%llu",
        (unsigned long long)work.recipes,(unsigned long long)work.recipe_hits,
        (unsigned long long)work.retained_recipe_bytes,(unsigned long long)work.recipe_evictions,
        (unsigned long long)work.palette_entries,(unsigned long long)work.palette_programs,
        (unsigned long long)work.palette_hits);
}

int main(int argc,char **argv) {
    if(argc!=3)return 2;
    const std::string_view scenario=argv[1];
    const bool stable=scenario=="frame-reuse",live=scenario=="live-frame";
    const bool sparse=scenario=="sparse-stream",subset=scenario=="subset-stream";
    const bool cold=scenario=="cold-stream" || sparse || subset;
    if(!stable && !cold && !live && scenario!="palette-cycle")return 2;
    namespace hw=ps2::renderer::gpu::hw;
    namespace image=hw::native_image;
    image::Registry registry;
    std::array<image::Texture,64> textures;
    for(unsigned t=0;t<textures.size();++t) {
        std::array<std::uint8_t,256> indices{};
        // Compare a crop using 16 scattered indices with both a full CLUT
        // and a CLUT defining only those 16 entries.
        for(unsigned i=0;i<indices.size();++i)
            indices[i]=std::uint8_t(sparse || subset ? (i*37+t)&0xf0u : (i*37)^t);
        textures[t].images[0]=registry.upload({t+1},{16,16,0x13},indices);
        textures[t].width=textures[t].height=16;
        textures[t].palette_format=2;textures[t].texa=0x8010;
    }
    std::vector<std::shared_ptr<const image::Palette>> palettes;
    std::bitset<512> valid;
    if(sparse)for(unsigned i=0;i<256;i+=16)valid.set(i);
    else valid.set();
    for(unsigned p=0;p<4096;++p) {
        std::array<std::uint32_t,512> entries{};
        for(unsigned i=0;i<entries.size();++i)entries[i]=(i*0x8111u+p)&65535u;
        palettes.push_back(registry.intern_palette(entries,valid));
    }
    hw::TextureDecoder decoder;
    std::array<std::shared_ptr<hw::DecodedTexture>,64> draws;
    constexpr unsigned frames=4096;
    const auto begin=std::clock();counting=true;
    for(unsigned frame=0;frame<frames;++frame) {
        if(!live)draws.fill({});
        for(unsigned t=0;t<textures.size();++t) {
            auto &input=textures[t];
            input.palette=palettes[stable || live ? 0 : cold ? (frame*64+t)%4096 : frame%32];
            draws[t]=decoder.prepare(input);
            checksum+=draws[t]->alpha.minimum+draws[t]->alpha.maximum;
        }
    }
    counting=false;
    const auto elapsed=1000.*double(std::clock()-begin)/CLOCKS_PER_SEC;
    const auto work=decoder.preparation_work();
    std::printf("{\"scenario\":\"%s\",\"round\":%s,\"draws\":%u,\"cpu_ms\":%.3f,\"allocations\":%llu"
                ",\"allocated_bytes\":%llu,\"source_programs\":%llu,\"program_hits\":%llu,\"checksum\":%llu",
        argv[1],argv[2],frames*64,elapsed,(unsigned long long)allocations,(unsigned long long)allocated_bytes,
        (unsigned long long)work.programs,(unsigned long long)work.program_hits,(unsigned long long)checksum);
    preparation_work(work);
    std::puts("}");
}
