// Pinned retail IMAGE chain and caller versus native source publications.
#include "at1_backdrop_source.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace ps2::renderer::gpu::hw {struct CapturedSceneColor {};}
using namespace ps2;
namespace source=ps2::at1_backdrop_source;
namespace layout=at1::backdrop;
static constexpr unsigned base=0xd00000,sp=0x1e00000,globals=0xc3ee20,kMaxDepth=32;
static std::uint64_t digest=1469598103934665603ull;
static unsigned publications,draws,flushes,barriers,yields,original_transfers;
static bool yield_requested,mutate_source,wide_ui,retained_bands;
static unsigned typed_draws;
static void check(bool b,const char *reason) {if(!b)throw std::runtime_error(reason);}
static void bytes(std::span<const std::uint8_t> v) {for(auto b:v)digest=(digest^b)*1099511628211ull;}
static void word(unsigned n) {bytes({reinterpret_cast<const std::uint8_t *>(&n),sizeof n});}
static void event(unsigned n) {word(0xfe000000u|n);}
static unsigned value(bool old,unsigned x,unsigned y,unsigned c) {return ((x*7)^(y*11)^(c*31)^(old?0x8a:0x02))&255;}
static void image(unsigned rows,unsigned bank,std::span<const std::uint8_t> image,unsigned stride) {
    check(image.size()==std::size_t(stride)*rows*3,"image byte extent");
    event(1);word(rows);word(bank);
    for(unsigned y=0;y<rows;++y) {
        bytes(image.subspan(std::size_t(y)*stride*3,layout::width*3));
        for(unsigned x=layout::width;x<stride;++x)for(unsigned c=0;c<3;++c)
            check(image[(y*stride+x)*3+c]==image[(y*stride+layout::width-1)*3+c],"band edge padding");
    }
    ++publications;
}
static bool publish(Cpu &,unsigned owner,const ps2::at1_tim2_transfer::Upload &upload) {
    check(owner==layout::display && upload.valid() && upload.source.object==layout::descriptor &&
          upload.source.part==0 && upload.source.bank==0 && upload.format==1 && upload.height==32 &&
          upload.width==1024,"band source identity or view changed");
    if(wide_ui) {
        ++publications;
        constexpr unsigned pad=191;
        const bool old=ld32(globals+8)<128 && publications%2;
        const unsigned band=(publications-1)/(ld32(globals+8)<128?2:1);
        for(unsigned row=0;row<upload.height;++row)for(unsigned ch=0;ch<3;++ch) {
            const unsigned offset=row*upload.width*3+ch,y=band*32+row;
            const auto sample=[&](unsigned x){return upload.pixels[offset+3*x];};
            check(sample(0)==layout::surround_color[ch] && sample(upload.width-1)==layout::surround_color[ch],
                  "outer apron color");
            check(sample(pad-1)==value(old,0,y,ch) && sample(pad+layout::width)==value(old,639,y,ch),
                  "band joins the unchanged edge");
            for(unsigned x=0;x<layout::width;++x)
                check(sample(pad+x)==value(old,x,y,ch),"wide band changes authored pixels");
        }
    } else image(upload.height,2,upload.pixels,upload.width);
    return true;
}
static bool publish_surface(Cpu &,const source::SurfaceImage &upload) {
    check(upload.valid() && upload.resources==ps2::at1_display_source::owner.current(),"surface source owner");
    check(upload.surround==wide_ui,"RGB surface surround ownership");
    std::vector<std::uint8_t> rgb;
    for(const unsigned pixel:*upload.source->surface_words())for(unsigned shift:{0u,8u,16u})rgb.push_back(pixel>>shift);
    image(upload.height,upload.target==upload.resources->colors[0]?0:1,rgb,upload.width);return true;
}
static void transfer(Cpu &c) {
    ++original_transfers;
    auto chain=ram_address::offset(c.r[4].w[0]);
    check((ld64(chain)&0xffffffffu)==0x10000003u,"retail chain header");
    check((ld64(chain+32)>>56)==1 && ld64(chain+48)==(16ull|(16ull<<32)),"retail CT24 tile format");
    unsigned n=0,offset_y=0;std::vector<std::uint8_t> pixels(layout::width*layout::height*3);
    for(auto at=chain+64;;at+=96) {
        const auto tag=ld64(at);
        if((tag>>28&7u)==7)break;
        check((tag&0xffffffffu)==0x10000004u && (ld64(at+80)&0xffffffffu)==0x30000030u,"retail tile chain");
        const auto pos=ld64(at+32);const unsigned x=unsigned(pos>>32)&2047,y=unsigned(pos>>48)&2047;
        if(!n)offset_y=y;
        check(x==n%40*16 && y-offset_y==n/40*16 && y-offset_y<448,"retail tile coordinates");
        const auto address=ram_address::offset(unsigned(ld64(at+80)>>32));
        for(unsigned row=0;row<16;++row)
            std::memcpy(pixels.data()+((std::size_t(y-offset_y)+row)*layout::width+x)*3,PS2_RAM+address+row*48,48);
        check(++n<=1120,"retail chain overrun");
    }
    check(n==80 || n==1120,"retail transfer tile count");
    pixels.resize(n*layout::tile_bytes);image(n/40*16,n==80?2:(offset_y?0:1),pixels,layout::width);
    c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
bool preempt(Cpu &c) {c.budget=1'000'000;if(yield_requested){yield_requested=false;++yields;return true;}return false;}
void dispatch(Cpu &,std::uint32_t,std::uint32_t) {throw std::runtime_error("unexpected dispatch");}
std::uint8_t slow_ld8(std::uint32_t) {throw std::runtime_error("foreign byte read");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::runtime_error("foreign word read");}
std::uint64_t slow_ld64(std::uint32_t) {throw std::runtime_error("foreign quad read");}
void slow_ld128(std::uint32_t,Reg128 &) {throw std::runtime_error("foreign vector read");}
void slow_st8(std::uint32_t,std::uint8_t) {throw std::runtime_error("foreign byte write");}
void slow_st32(std::uint32_t at,std::uint32_t value) {const auto physical=ram_address::offset(at);check(physical<=kRamSize-4,"foreign word write");std::memcpy(g_ram+physical,&value,4);}
void slow_st64(std::uint32_t at,std::uint64_t value) {const auto physical=ram_address::offset(at);check(physical<=kRamSize-8,"foreign quad write");std::memcpy(g_ram+physical,&value,8);}
void slow_st128(std::uint32_t,const Reg128 &) {throw std::runtime_error("foreign vector write");}
}
namespace ps2::gen {
void unit_000D(Cpu &,unsigned,unsigned);
void unit_000C(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(entry==199 || entry==203 || entry==245 || entry==249,"unexpected material state leaf");
    if(entry==199){check(!PATCHED,"native backdrop called retired texture barrier");++barriers;}
    else {
        // The source wrappers consume 4/5, 4/5/6 or 4/5/6/7; caller-save
        // registers left by removed synchronization are not material inputs.
        event(entry);const auto last=entry==245?6u:entry==249?7u:8u;
        for(unsigned n=4;n<last;++n)word(c.r[n].w[0]);
    }
    c.pc=c.r[31].w[0];
}
void unit_0004(Cpu &c,unsigned entry,unsigned) {
    check(entry==119 && c.r[4].w[0]==layout::display,"unexpected sprite author");
    if(PATCHED) {
        Cpu writer=c;
        writer.r[29].w[0]-=48;
        st64(writer.r[29].w[0]+32,c.r[31].d[0]);
        const auto record=c.r[5].w[0];
        if(const auto band=source::take_band(writer,ld32(record+80),record)) {
            const auto &raster=band.pending->shared();
            if(raster.raster)++typed_draws;
        }
        const unsigned x0=ld32(record+32),x1=ld32(record+64),u1=ld32(record+48);
        auto left=x0,right=x1,uv=u1;
        source::surround_band_sprite(writer,ld32(record+80),left,right,uv);
        const unsigned pad=wide_ui?191*16:0;
        check(left==x0-pad && right==x1+pad && uv==u1+2*pad && uv<=16383,
              "native strip keeps the authored horizontal texel rate");
    }
    event(4);bytes({PS2_RAM+c.r[5].w[0],96});++draws;
    if(draws==4){yield_requested=true;c.budget=-1;}
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    check(!PATCHED,"native backdrop called retired packet drain");
    check(entry==259 && c.r[4].w[0]==layout::display,"unexpected packet flush");
    ++flushes;
    c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned entry,unsigned) {check(entry==132,"unexpected SDK leaf");c.r[2].d[0]=0;c.pc=c.r[31].w[0];}
void unit_0090(Cpu &c,unsigned entry,unsigned) {check(entry==314,"unexpected path leaf");c.r[2].d[0]=0;c.pc=c.r[31].w[0];}
#include "retail_backdrop.inc"
}

int main(int argc,char **argv) try {
    check(argc==6 || argc==8,"ELF, alpha, tint, bank, mode, optional caller and wide state required");
    std::ifstream input(argv[1],std::ios::binary);input.seekg(0x1000);
    input.read(reinterpret_cast<char *>(g_ram+0x100000),9938616);check(bool(input),"retail input");
    const auto alpha=unsigned(std::stoul(argv[2])),tint=unsigned(std::stoul(argv[3])),bank=unsigned(std::stoul(argv[4]));
    const bool native=PATCHED;
    mutate_source=std::string_view(argv[5])=="drift";
    retained_bands=std::string_view(argv[5])=="retained";
    const auto caller=argc==8?unsigned(std::stoul(argv[6],nullptr,16)):0u;
    wide_ui=argc==8 && std::string_view(argv[7])=="1";
    if(std::string_view(argv[5])=="classic") at1::camera::publish_x_scale(1.f);
    source_memory_revision::replace_ram(g_ram);
    st32(0x58e058,base);st32(0x58e05c,0x3000);st32(layout::display+32,bank);
    st64(layout::descriptor+32,0x3000u|(10ull<<14)|(1ull<<20)|(10ull<<26)|(5ull<<30));
    st32(globals,4096);st32(globals+4,4096);st32(globals+8,alpha);st32(globals+12,0);
    st32(globals+16,tint?0x71352bu:0x808080u);st32(globals+20,tint?11u:0u);st32(globals+24,tint?7u:0u);
    Cpu initializer{};
    initializer.r[16].w[0]=layout::descriptor;
    initializer.r[29].w[0]=sp;
    initializer.budget=1'000'000;
    gen::descriptor_source::unit_000C(initializer,340,0);
    for(unsigned band=0;band<14;++band) {
        const unsigned record=globals+32+96*band;
        const unsigned x=(1728+ld32(globals+20))*16, y=(1824+ld32(globals+24)+32*band)*16;
        check(ld32(record+32)==x && ld32(record+36)==y && ld32(record+64)==x+640*16 &&
              ld32(record+68)==y+32*16 && ld32(record+16)==8 && ld32(record+20)==8 &&
              ld32(record+48)==10248 && ld32(record+52)==520 && ld32(record+80)==1,
              "retail title strip bounds, UVs and material");
    }
    Cpu builder{};builder.r[29].w[0]=sp;builder.r[31].w[0]=0xf00000;builder.budget=1'000'000;
    if(!native) {
        gen::unit_000C(builder,331,0);
        check(builder.pc==0xf00000 && builder.r[29].w[0]==sp,"retail constructor continuation");
    }
    for(bool old:{false,true})for(unsigned y=0;y<layout::height;++y)for(unsigned x=0;x<layout::width;++x)for(unsigned ch=0;ch<3;++ch) {
        const auto tile=(y/16)*40+x/16,pixel=(y%16)*16+x%16;
        g_ram[base+(old?layout::old_offset:layout::current_offset)+tile*768+pixel*3+ch]=std::uint8_t(value(old,x,y,ch));
    }
    if(native) {
        namespace resources=at1::display_resources;
        at1_display_source::owner.initialize(layout::display,scene_source::world_epoch.load(),
            {640,448,resources::ColorFormat::rgb8,resources::DepthFormat::unsigned16},{640,448,true,false});
        if(retained_bands)for(bool old:{true,false}) {
            struct Tiles final : resources::CapturePixels {
                std::vector<std::uint8_t> rgb;
                std::span<const std::uint8_t> read() const override {return rgb;}
            };
            auto tiles=std::make_shared<Tiles>();
            const auto at=base+(old ? layout::old_offset : layout::current_offset);
            tiles->rgb.assign(g_ram+at,g_ram+at+layout::rgb_bytes);
            // One edited current band must use conventional publication.
            if(!old)tiles->rgb[3*layout::band_height*layout::width*3]^=1u;
            auto raster=std::make_shared<renderer::gpu::hw::CapturedSceneColor>();
            const auto current=at1_display_source::owner.current();
            source::end_current_capture();
            const resources::CaptureSpan span{current,current->colors[0],0,layout::tile_count,true};
            source::pending_backdrop.before(span,base,false);
            source::pending_backdrop.after(span,std::make_shared<resources::ReadyCapture>(
                resources::CapturedTiles{tiles,raster,0,layout::rgb_bytes}));
            // This fixture's already populated bank includes an actual guest edit.
            if(!old)st8(at+3*layout::band_height*layout::width*3,ld8(at+3*layout::band_height*layout::width*3));
        }
        source::band_submit.store(+[](const at1::display_resources::BandImage &band) {
            const auto linear=band.band.pending->linear_band(band.band.top,band.width,band.band.padding);
            Cpu unused{};
            return publish(unused,layout::display,{{layout::descriptor,0,0},band.width,32,1,linear});
        });
        ps2::at1_tim2_transfer::submit.store(publish);source::surface_submit.store(publish_surface);
    }
    Cpu c{};c.r[29].w[0]=sp;c.r[31].w[0]=caller?0x134ca0:0xf00000;
    c.r[4].w[0]=layout::display;c.budget=1'000'000;
    st64(sp+16,caller);
    for(unsigned n=16;n<=23;++n)c.r[n].d[0]=0x1234+n;
    const auto before=c;
    if(mutate_source){check(native,"negative control requires native source");st32(0x1346f4,ld32(0x1346f4)^4u);}
    bool refused=false;
    try {
        gen::unit_000D(c,47,0);
        while(c.pc!=before.r[31].w[0]) {
            check((c.pc&kUnwind) && yields==1,"caller continuation after yield");c.pc&=~kUnwind;
            gen::resume_backdrop(c);
        }
    } catch(const std::runtime_error &) {if(!mutate_source)throw;refused=true;}
    if(mutate_source) {check(refused && !publications && !draws,"changed source emitted partial native output");std::puts("PASS drift");return 0;}
    check(c.r[29].w[0]==sp && c.r[31].d[0]==before.r[31].d[0],"caller stack/return changed");
    for(unsigned n=16;n<=23;++n)check(c.r[n].d[0]==before.r[n].d[0],"callee-saved register changed");
    const auto expected=alpha==128 && !tint?1u:alpha==128?14u:28u;
    check(publications==expected && draws==(expected==1?0u:expected) &&
          flushes==(native?0u:draws) && barriers==(native?0u:draws),"source operation order/count");
    check(original_transfers==(native?0u:expected),"native source still called retired IMAGE SDK");
    if(native && expected==1) {
        const unsigned at=base+layout::current_offset;
        const auto resources=at1_display_source::owner.current();
        const auto first=source::surface_view(resources,base);
        check(first==source::surface_view(resources,base),"unchanged backdrop must retain its immutable pixels");
        const auto prior=first->pixels(0,1)[0];
        st8(at,std::uint8_t(prior^1u));
        const auto next=source::surface_view(resources,base);
        check(next!=first && next->pixels(0,1)[0]==(prior^1u) && first->pixels(0,1)[0]==prior,
              "backdrop write or retained pixels");
    }
    if(native && retained_bands) {
        check(typed_draws==27,"an edited or moved backdrop band took the wrong path");
        static std::vector<at1::display_resources::BandImage> ordered;
        source::band_submit.store(+[](const at1::display_resources::BandImage &image) {
            check(image.valid(),"invalid ordered captured IMAGE");
            ordered.push_back(image);
            return true;
        });
        auto author=c;author.r[18].w[0]=layout::display;
        source::publish_band(author,0,false,false); // checkpoint before 111844
        const auto record=globals+32+96;
        st32(record+80,2);
        source::publish_band(author,1,true,true); // sprite selects another descriptor
        st32(record+80,1);
        check(ordered.size()==2 && ordered[0].band.pending->shared().raster==source::pending_backdrop.snapshot->shared().raster &&
              ordered[1].band.pending->shared().raster==source::previous_capture.snapshot->shared().raster && ordered[1].band.top==32 &&
              !source::prepared_band.source,"standalone IMAGE depended on an adjacent sprite");
        source::publish_band(author,2,false,true); // no matching draw consumes the hint
        check(ordered.size()==3 && ordered.back().band.top==64 && source::prepared_band.source,
              "a skipped adjacent draw lost its IMAGE publication");
    }
    event(6);bytes({g_ram+globals,32+14*96});word(yields);
    std::printf("PASS backdrop outputs=%u draws=%u hash=%016llx\n",publications,draws,static_cast<unsigned long long>(digest));
} catch(const std::exception &e) {std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
