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
        const CaptureSpan span{resources,resources->colors[0],first,count,true};
        pending_backdrop.before(span,base,true);
        const auto bytes=captured.rgb();
        copy_to_ram(at+first*tile_bytes,bytes.data(),bytes.size());
        pending_backdrop.after(span,std::make_shared<ReadyCapture>(captured));
    };
    write(0,half);
    assert(!surface_view(resources,base)->shared().raster);
    store_ram(at+17,std::uint8_t(99)); // earlier span changed while the EE yielded
    write(half,half);
    assert(!surface_view(resources,base)->shared().raster);
    store_ram(at+17,std::uint8_t(45));
    assert(surface_view(resources,base)->shared().raster==raster);
    // A neighbor on the same subscribed page preserves the HD raster.
    fill_ram(at+rgb_bytes,1,4);
    assert(surface_view(resources,base)->shared().raster==raster);
    // A bulk DMA publication intersects the capture on its last page.
    fill_ram(at+rgb_bytes-2,0,8);
    assert(!surface_view(resources,base)->shared().raster);
    fill_ram(at+rgb_bytes-2,45,2);
    assert(surface_view(resources,base)->shared().raster==raster);

    constexpr unsigned band=5,extent=width*band_height*3;
    const auto old=base+old_offset;
    copy_to_ram(old,g_ram+at,rgb_bytes);
    end_current_capture();
    assert(!surface_view(resources,base)->shared().raster);
    assert(band_view(resources,base,band,true,false)->shared().raster==raster);
    store_ram(old+extent*band+9,std::uint8_t(2));
    assert(!band_view(resources,base,band,true,false)->shared().raster);
    assert(band_view(resources,base,band+1,true,false)->shared().raster==raster);
    assert(band_view(resources,base,band,false,false)->shared().raster==raster);
    // A one-row flash at a band boundary must not be extruded across
    // either wing. An adjacent edit invalidates only a padded snapshot,
    // with an immutable version held by the previous publication.
    const auto held=band_view(resources,base,band+1,true,false,band_padding);
    const auto strip=[&](const auto &view,unsigned index) {
        return view->linear_band(index*band_height,band_view_width,band_padding);
    };
    const auto channel=[](auto data,unsigned x,unsigned y){return data[3*(y*band_view_width+x)];};
    constexpr unsigned outer=band_padding-1-12;
    const auto before=channel(strip(held,band+1),outer,0);
    const auto last_row=old+band*extent+columns*tile_bytes+(tile-1)*tile*pixel_bytes;
    store_ram(last_row,std::uint8_t(255));
    const auto next=band_view(resources,base,band+1,true,false,band_padding);
    assert(next!=held && !next->shared().raster && band_view(resources,base,band+1,true,false)->shared().raster==raster);
    const auto below=channel(strip(next,band+1),outer,0);
    assert(below>before && channel(strip(held,band+1),outer,0)==before);
    const auto prior_snapshot=band_view(resources,base,band,true,false,band_padding);
    const auto prior=strip(prior_snapshot,band);
    assert(channel(prior,band_padding,31)==255 && channel(prior,band_padding-1,31)==255);
    const auto above=channel(prior,outer,31);
    assert(above>=below && above-below<=4 && above<70);
    assert(channel(prior,band_padding+width+12,31)==before);
    // Materialized RGB24 must agree with the guest fade through the entire
    // apron, including the last two endpoint texels and the longer clamped
    // descriptor exposed to the sampler in 4:3.
    const auto flat_snapshot=band_view(resources,base,band+1,true,false);
    for(const auto stride:{band_view_width,2*band_view_width}) {
        const auto flat=flat_snapshot->linear_band(
            (band+1)*band_height,stride,0);
        const auto right=width-1;
        for(unsigned x=width;x<stride;++x)
            for(unsigned c=0;c<pixel_bytes;++c)assert(flat[x*pixel_bytes+c]==flat[right*pixel_bytes+c]);
    }
    // Last source row has a one-channel flash on the left, testing near-edge
    // smoothing independently of the constant right-hand edge.
    for(unsigned c=0;c<pixel_bytes;++c) {
        const auto y=(band+1)*band_height-1;
        const auto edge=[&](unsigned row){return !c && row==y ? 255u : 45u;};
        const auto light=surround_light(y,edge);
        for(unsigned x=0;x<band_padding;++x)
            assert(prior[3*(31*band_view_width+x)+c]==surround_sample(edge(y),light,c,band_padding-1-x));
        for(unsigned x=width+band_padding;x<band_view_width;++x)
            assert(prior[3*(31*band_view_width+x)+c]==surround_sample(45,45,c,x-width-band_padding));
    }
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
    assert(current_view.image);
    retire_capture();
    assert(!current_view.image && !prepared_band.source && !surface_view(resources,base)->shared().raster);
    assert(queued.raster==raster && !band_view(resources,base,band,false,false)->shared().raster);
}
