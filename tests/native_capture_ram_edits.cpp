#include "at1_backdrop_source.hpp"
#include <cassert>
#include <stdexcept>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
void slow_st64(std::uint32_t, std::uint64_t) { throw std::logic_error("unexpected non-RAM store"); }
}
namespace ps2::renderer::gpu::hw {struct CapturedSceneColor {};}

int main() {
    using namespace ps2;
    using namespace at1::display_resources;
    using namespace at1::backdrop;
    using namespace at1_backdrop_source;
    struct Tiles final : CapturePixels {
        std::vector<std::uint8_t> pixels=std::vector<std::uint8_t>(rgb_bytes,45);
        std::span<const std::uint8_t> read() const override {return pixels;}
    };
    Owner owner;
    const auto resources=owner.initialize(display,1,{width,height,ColorFormat::rgb8,DepthFormat::unsigned16},
        {width,height,true,false});
    const auto tiles=std::make_shared<Tiles>();
    const auto raster=std::make_shared<renderer::gpu::hw::CapturedSceneColor>();
    constexpr unsigned base=0x1000000,at=base+current_offset,half=tile_count/2;
    const auto write=[&](unsigned first,unsigned count) {
        const CapturedTiles captured{tiles,raster,first*tile_bytes,count*tile_bytes};
        backdrop_capture.append({resources,resources->colors[0],first,count,true},base,captured,true);
        const auto bytes=captured.rgb();
        copy_to_ram(at+first*tile_bytes,bytes.data(),bytes.size());
    };
    write(0,half);
    assert(!captured_backdrop(resources,base));
    store_ram(at+17,std::uint8_t(99)); // earlier span changed while the EE yielded
    write(half,half);
    assert(!captured_backdrop(resources,base));
    store_ram(at+17,std::uint8_t(45));
    assert(captured_backdrop(resources,base)==raster);
    // A neighbor on the same subscribed page preserves the HD raster.
    fill_ram(at+rgb_bytes,1,4);
    assert(captured_backdrop(resources,base)==raster);
    // A bulk DMA publication intersects the capture on its last page.
    fill_ram(at+rgb_bytes-2,0,8);
    assert(!captured_backdrop(resources,base));
    fill_ram(at+rgb_bytes-2,45,2);
    assert(captured_backdrop(resources,base)==raster);

    constexpr unsigned band=5,extent=width*band_height*3;
    const auto old=base+old_offset;
    copy_to_ram(old,g_ram+at,rgb_bytes);
    end_current_capture();
    assert(!captured_backdrop(resources,base));
    assert(captured_band(resources,base,band,true)==raster);
    store_ram(old+extent*band+9,std::uint8_t(2));
    assert(!captured_band(resources,base,band,true));
    assert(captured_band(resources,base,band+1,true)==raster);
    assert(captured_band(resources,base,band,false)==raster);
    // Only the authored old/current sprite for this record may consume it.
    Cpu cpu{};cpu.r[29].w[0]=0x5000-48;
    for(auto caller:{0x134724u,0x134788u,0x134888u}) {
        prepared_band={{raster,band*band_height,0,RasterGrid::guest},0x5000,0x6000};
        st64(cpu.r[29].w[0]+32,caller);
        assert(!take_band(cpu,1,0x6004));
        assert(take_band(cpu,1,0x6000).grid==RasterGrid::guest);
        assert(!take_band(cpu,1,0x6000));
    }

    prepared_band={{raster,0,0},0x5000,0x6000};
    const auto queued=prepared_band.source;
    surface_pixels.read(at);
    assert(surface_pixels.words);
    retire_capture();
    assert(!captured_backdrop(resources,base) && !prepared_band.source && !surface_pixels.words);
    assert(queued.raster==raster && !captured_band(resources,base,band,false));
}
