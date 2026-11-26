// Actual GPU command owner and WGPU recorder; synthetic source bytes, retained D007 strip geometry.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main
#include <string_view>

namespace ps2::gs::gpu {
namespace {
constexpr unsigned texbp=0x1000, palbp=0x2c50, bg_rgb=0x603040, front_rgb=0x2797d7, tail_rgb=0x7d3282;
constexpr unsigned early_high=0xbe755028, early_low=0x207bbcda;
constexpr atlas_dma::SideQuad original{{{{37825,30919,1984,4080,0}, {39905,30919,2103,3056,0},
    {37825,36423,1981,4080,2752}, {39905,36423,2101,3056,2752}}},0x20058a0621b11000ull,176,0};
static_assert(original.rgba==0x80808080u);
static_assert(hw::SceneSideQuad{}.rgba==0x80808080u);

State apron_state(unsigned bank) {
    State s{};
    s.prim=6; s.prmodecont=s.colclamp=1; s.texa=0x8000008080ull;
    auto &c=s.ctx[0];
    c.xyoffset=0x720000006c00ull; c.scissor=0x1bf0000027f0000ull;
    c.frame=0x10a0000u|bank; c.zbuf=0xa000118u;
    // An unrelated live TEX0 must not override the transported exact row.
    c.tex0=0x20058a8621b11400ull; c.tex1=0x60; c.clamp=5; c.alpha=0x8000000044ull; c.test=0x5140b;
    return s;
}
void apron_solid(State s,unsigned x,unsigned y,unsigned w,unsigned h,unsigned z,unsigned rgb,bool clear=false) {
    auto &c=s.ctx[0]; c.test=clear?0x30000:0x50000;
    Vertex v[2]{};
    for(unsigned i=0;i<2;++i) {
        auto &p=v[i]; p.x=27648+16*(x+i*w); p.y=29184+16*(y+i*h); p.z=z;
        p.r=rgb; p.g=rgb>>8; p.b=rgb>>16; p.a=128;
    }
    ++g_setup_generation;
    draw(s,v,2);
}
void apron_upload(unsigned bp,unsigned width,unsigned psm,unsigned w,unsigned h,const void *data,std::size_t bytes) {
    State s{};
    s.bitbltbuf=(std::uint64_t(bp)<<32)|(std::uint64_t(width)<<48)|(std::uint64_t(psm)<<56);
    s.trxreg=w|(std::uint64_t(h)<<32);
    image_begin(s);
    image_data(static_cast<const std::uint8_t *>(data),bytes);
}
std::array<unsigned,256> apron_palette(unsigned high,unsigned low) {
    std::array<unsigned,256> colors;
    colors.fill(0x8000ff00u);
    // Independent check coordinates for the GS CSM1 bit 3/4 permutation:
    // index 141 (0x8d) -> 0x95, index 27 (0x1b) -> 0x1b.
    colors[0x95]=high; colors[0x1b]=low;
    return colors;
}
unsigned apron_blend(unsigned dst,unsigned rgba,unsigned fog=255,unsigned fog_color=0) {
    unsigned out=0;
    for(unsigned c=0;c<3;++c) {
        const int old=(dst>>(c*8))&255;
        const int src=(int(fog)*int((rgba>>(c*8))&255)+(255-int(fog))*int((fog_color>>(c*8))&255))>>8;
        out |= unsigned(std::clamp(old+(((src-old)*int(rgba>>24))>>7),0,255))<<(c*8);
    }
    return out;
}
unsigned apron_modulate(unsigned texture,unsigned vertex) {
    // Independent GS MODULATE oracle, including texture alpha and channel
    // saturation before fog, alpha test and source-over blending.
    unsigned result=0;
    for(unsigned channel=0;channel<4;++channel) {
        const auto t=(texture>>(8*channel))&255u, v=(vertex>>(8*channel))&255u;
        result|=std::min(255u,(t*v)>>7)<<(8*channel);
    }
    return result;
}
// Same GPU, same source and target, exact pixel comparison against one
// original feedback copy and pass per quad. Include a late quad overlapping
// the first (not second) one so checking only the previous rect cannot pass.
void apron_feedback_batches(const std::vector<std::uint8_t> &indices,
                            const std::array<unsigned,256> &palette, unsigned aw, unsigned ah) {
    const auto apitch=(aw*4+255)&~255u;
    constexpr std::array<std::array<unsigned,3>,3> tops{{{128,202,262},{128,202,152},{128,140,152}}};
    constexpr std::array<unsigned,3> pass_savings{2,1,0};
    constexpr std::array<unsigned,3> tints{0x4080a0c0u,0x2080c060u,0x6070a050u};
    for(unsigned scenario=0;scenario<tops.size();++scenario) {
        std::vector<unsigned> expected;
        unsigned baseline_passes=0;
        for(bool batch:{false,true}) {
            hw::scene_reset(); hw::scene_extent(aw,ah,640,448,true);
            const auto live=apron_state(0);
            apron_solid(live,0,0,640,448,0,bg_rgb,true);
            apron_solid(live,630,120,92,20,3000,front_rgb);
            apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
            apron_upload(palbp,1,PSMCT32,16,16,palette.data(),sizeof palette);
            auto quads=std::array{original,original,original};
            for(unsigned i=0;i<quads.size();++i) {
                auto &q=quads[i];
                q.rgba=tints[i];
                for(unsigned v=0;v<4;++v) {
                    q.strip[v].y16=29184+16*(tops[scenario][i]+(v>=2?49:0));
                    q.strip[v].z=2048;
                }
            }
            const auto before=render_passes;
            if(batch) draw_qmap_apron(live,quads);
            else for(const auto &q:quads) draw_qmap_apron(live,{&q,1});
            apron_solid(live,630,215,115,50,1200,tail_rgb);
            flush_all();
            const auto pic=hw::scene_picture({0,10,1,0,0,640,448,0,false,false,43309,false,true,true},true);
            need(pic.width==aw && pic.height==ah,"feedback batch lost scene selection");
            auto out=make_buffer(apitch*ah,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
            hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(out,apitch);
            submit();
            const auto passes=render_passes-before;
            std::vector<unsigned> rgba(apitch*ah/4);
            need(read_replay_buffer(out,rgba.size()*4,rgba.data()),"feedback batch readback");
            wgpuBufferRelease(out);
            // Readback pitch padding is not part of the rendered image.
            for(unsigned y=0;y<ah;++y) std::fill_n(rgba.data()+y*apitch/4+aw,apitch/4-aw,0u);
            if(!batch) {
                baseline_passes=passes; expected=std::move(rgba);
                const auto x=unsigned((0.75*655+80)*aw/640), y=unsigned(160.*ah/448);
                auto color=bg_rgb;
                for(unsigned i=0;i<quads.size();++i)
                    if(tops[scenario][i]<160 && 160<tops[scenario][i]+49)
                        color=apron_blend(color,apron_modulate(early_high,tints[i]));
                const auto actual=expected[y*apitch/4+x]&0xffffffu;
                need(color!=bg_rgb && actual==color,"sequential reference did not exercise destination RGB feedback");
            } else {
                need(rgba==expected,"grouped feedback changed pixels or source order");
                if(passes+pass_savings[scenario]!=baseline_passes)
                    std::cerr<<"scenario="<<scenario<<" passes="<<baseline_passes<<" -> "<<passes
                             <<" expected savings="<<pass_savings[scenario]<<'\n';
                need(passes+pass_savings[scenario]==baseline_passes,"disjoint Qmap draws did not share a render pass");
                std::cout<<"Qmap feedback scenario "<<scenario<<": "<<baseline_passes<<" -> "<<passes
                         <<" render passes; identical RGBA\n";
            }
        }
    }
}
int apron_run(unsigned aw, unsigned ah) {
    build_tables(); need(init(Mode::primary)&&g_scale==1,"offscreen GPU");
    need(wgpuGetVersion()==0x1d000101,"pinned WGPU");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    need(hw::scene_init(ctx),"production scene pipelines"); g_pc_scene=true;
    std::array<unsigned,512> canon_clut; canon_clut.fill(0x807a0d55u);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,canon_clut.data(),sizeof canon_clut);
    const auto late=apron_palette(0x800060feu,0x80e03008u), early=apron_palette(early_high,early_low);
    std::vector<std::uint8_t> indices(256*256), old_indices(256*256,27);
    for(unsigned i=0;i<indices.size();++i) indices[i]=i%256>=227?141:27;
    enum Variant {Off, On, BadTexFirst, BadTexLast, WrongFrameFirst, WrongFrameLast,
                  WrongDepthFirst, WrongDepthLast, Tint, TintFog, TintLowAlpha,
                  OffBank1, OnBank1, WrongPair, PaletteAlias, DepthAlias,
                  Left, LeftT8H128, LeftT4HL, LeftT8, LeftT8ColorAlias, Classic, NoOpen};
    constexpr unsigned left_fog=120, left_fog_color=0x395e21;
    std::vector<unsigned> canonical(kMemorySize/4), reference(canonical.size());
    for(auto variant:{Off,On,BadTexFirst,BadTexLast,WrongFrameFirst,WrongFrameLast,
                      WrongDepthFirst,WrongDepthLast,Tint,TintFog,TintLowAlpha,
                      OffBank1,OnBank1,WrongPair,PaletteAlias,DepthAlias,
                      Left,LeftT8H128,LeftT4HL,LeftT8,LeftT8ColorAlias,Classic,NoOpen}) {
        const bool left = variant>=Left && variant<=LeftT8ColorAlias;
        const bool mixed = variant>=BadTexFirst && variant<=WrongDepthLast;
        const bool tinted = variant>=Tint && variant<=TintLowAlpha;
        const unsigned bank=(variant==OffBank1 || variant==OnBank1)?0x8c:0;
        const bool enabled=variant==On || variant==OnBank1 || mixed || tinted;
        const unsigned tint=tinted ? (variant==TintLowAlpha ? 0x20d040b0u : 0x40d040b0u) : 0x80808080u;
        const unsigned fog=variant==TintFog ? left_fog : 255u;
        const unsigned fog_color=variant==TintFog ? left_fog_color : 0u;
        const bool wide=variant!=Classic;
        const unsigned width=wide?aw:(ah/3u)*4u;
        const unsigned pitch=(width*4+255)&~255u;
        hw::scene_reset(); hw::scene_extent(width,ah,640,448,wide);
        const auto live=apron_state(bank);
        // Before the callback: pending palette and index writes with old values
        // already in VRAM. Subsequent writes poison the same exact resource.
        apron_upload(texbp,4,PSMT8H,256,256,old_indices.data(),old_indices.size());
        apron_upload(palbp,1,PSMCT32,16,16,late.data(),sizeof late);
        flush_all(); submit();
        if(variant!=NoOpen) {
            apron_solid(live,0,0,640,448,0,bg_rgb,true);
            apron_solid(live,630,120,92,42,3000,front_rgb);
        }
        apron_upload(texbp,4,PSMT8H,256,256,indices.data(),indices.size());
        apron_upload(palbp,1,PSMCT32,16,16,early.data(),sizeof early);
        if(variant!=Off && variant!=OffBank1) {
            auto q=original;
            auto state=live;
            if(tinted) {
                q.rgba=tint;
                q.fog=fog;
                q.fog_color=fog_color;
            }
            if(variant==WrongPair) state.ctx[0].zbuf^=1u;
            if(variant==PaletteAlias) q.tex0=(q.tex0&~(0x3fffull<<37))|(std::uint64_t(bank*32)<<37);
            if(variant==DepthAlias) q.tex0=(q.tex0&~0x3fffull)|0x2300u;
            if(left) for(auto &v:q.strip) v.x16=27648-1000+(v.x16-37825)/4;
            if(variant==LeftT8H128 || variant==LeftT8 || variant==LeftT8ColorAlias) {
                const auto psm = variant==LeftT8H128 ? PSMT8H : PSMT8;
                q.tex0 = (original.tex0 & ~0x3ffffffffull) | 0x1800u | (2ull<<14) |
                         (std::uint64_t(psm)<<20) | (7ull<<26) | (7ull<<30);
                std::vector<std::uint8_t> samples(128*128,141);
                apron_upload(0x1800,2,psm,128,128,samples.data(),samples.size());
                if(variant==LeftT8ColorAlias) q.tex0&=~0x3fffull;
            }
            if(variant==LeftT4HL) {
                q.tex0=(original.tex0 & ~0x3ffffffull)|0x1800u|(4ull<<14)|(std::uint64_t(PSMT4HL)<<20);
                q.strip[1].y16+=96;
                q.strip[2].x16+=64;
                q.fog=left_fog;
                q.fog_color=left_fog_color;
                // Poison the high nibble. T4HL takes the low nibble 11.
                std::vector<unsigned> samples(256*256,0xeb000000u);
                apron_upload(0x1800,4,PSMCT32,256,256,samples.data(),samples.size()*4);
                std::array<unsigned,16> colors{};
                colors[11]=early_high;
                apron_upload(palbp,1,PSMCT32,8,2,colors.data(),sizeof colors);
            }
            const auto cslot=g_clut_slot, cload=g_clut_loads;
            if(mixed) {
                // Both source contexts can share one command boundary. A
                // refused neighbor must neither hide this valid draw nor paint
                // a second copy of it, regardless of source list order.
                state.ctx[1]=state.ctx[0];
                if(variant==BadTexFirst || variant==BadTexLast) state.ctx[1].tex1=0x61u;
                if(variant==WrongFrameFirst || variant==WrongFrameLast) state.ctx[1].frame^=0x8cu;
                if(variant==WrongDepthFirst || variant==WrongDepthLast) state.ctx[1].zbuf^=1u;
                auto neighbor=q;
                neighbor.context=1;
                const bool first=variant==BadTexFirst || variant==WrongFrameFirst || variant==WrongDepthFirst;
                const std::array batch=first ? std::array{neighbor,q} : std::array{q,neighbor};
                draw_qmap_apron(state,batch);
            } else draw_qmap_apron(state,{&q,1});
            need(state.ctx[0].tex0==live.ctx[0].tex0 && state.prim==live.prim,"callback rewrote live GS state");
            need(g_clut_slot==cslot && g_clut_loads==cload,"side draw changed canonical palette latch");
        }
        if(variant==NoOpen) {
            need(!hw::scene_attachment_for_buffers({bank*32,10,1},0x2300,0x3a).generation,"apron opened an invalid target");
            flush_all(); submit();
            continue;
        }
        apron_upload(palbp,1,PSMCT32,16,16,late.data(),sizeof late);
        apron_upload(texbp,4,PSMT8H,256,256,old_indices.data(),old_indices.size());
        apron_solid(live,630,215,115,50,1200,tail_rgb);
        flush_all();
        const auto pic=hw::scene_picture({bank*32,10,1,0,0,640,448,0,false,false,43309,false,true,true},true);
        need(pic.width==width && pic.height==ah,"ordinary scene selection lost");
        auto out=make_buffer(pitch*ah,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(out,pitch);
        submit();
        std::vector<unsigned> rgba(pitch*ah/4);
        need(read_replay_buffer(out,rgba.size()*4,rgba.data()),"native color readback");
        wgpuBufferRelease(out);
        const auto at=[&](float x,float y) {
            const auto px=unsigned((wide?0.75f*x+80.f:x)*width/640.f), py=unsigned(y*ah/448.f);
            return rgba[py*pitch/4+px]&0xffffffu;
        };
        const auto pixel=[&](float x,float y,unsigned expected,const char *msg) {
            const auto actual=at(x,y);
            if (actual!=expected) std::cerr<<"variant="<<variant<<" logical="<<x<<','<<y<<" got="<<std::hex<<actual<<" want="<<expected<<std::dec<<'\n';
            need(actual==expected,msg);
        };
        pixel(639,185,bg_rgb,"native apron leaked into the classic aperture");
        if(wide) {
            if(left) {
                const auto fill = variant==LeftT4HL ? apron_blend(bg_rgb,early_high,left_fog,left_fog_color)
                                                    : apron_blend(bg_rgb,early_high);
                pixel(-56,185,variant==LeftT8ColorAlias?bg_rgb:fill,"left native draw and source material/fog");
                pixel(0,185,bg_rgb,"left apron crossed the classic edge");
                pixel(-96,185,bg_rgb,"left apron painted outside its geometry");
            }
            pixel(655,143,front_rgb,"side draw overtook earlier depth");
            const auto high=apron_modulate(early_high,tint), low=apron_modulate(early_low,tint);
            pixel(655,185,enabled?apron_blend(bg_rgb,high,fog,fog_color):bg_rgb,"source RGBA, latest T8H/CSM1 palette+index and blend");
            pixel(730,185,enabled?apron_blend(bg_rgb,low,fog,fog_color):bg_rgb,"alpha-test fail must still paint RGB");
            pixel(655,240,enabled && (high>>24)>=64 ? apron_blend(bg_rgb,high,fog,fog_color) : tail_rgb,
                  "following draw must test depth after modulated alpha / FB_ONLY");
            pixel(730,240,tail_rgb,"FB_ONLY incorrectly wrote native Z");
            if(enabled) {
                // Between the two texture columns; the physical pixel center
                // determines a fractional alpha and RGB from both palette rows.
                const double x=693;
                const unsigned px=unsigned((0.75*x+80)*width/640);
                const double guest=((px+0.5)*640.0/width-80.0)/0.75;
                const double high=255.0-(guest-636.0625)*64.0/130.0-226.5;
                need(high>0.1 && high<0.9,"oracle did not reach a mixed bilinear sample");
                unsigned rgba=0;
                for(unsigned c=0;c<4;++c) {
                    const auto lo=(early_low>>(8*c))&255u, hi=(early_high>>(8*c))&255u;
                    rgba|=unsigned(std::lround(lo*(1-high)+hi*high))<<(8*c);
                }
                pixel(x,185,apron_blend(bg_rgb,apron_modulate(rgba,tint),fog,fog_color),
                      "bilinear sample must precede source modulation, fog and blend");
            }
        }
        if(variant<=OnBank1) {
            need(read_back(g_vram,canonical.size()*4,canonical.data()),"packed VRAM readback");
            if(enabled) need(canonical==reference,"native-only apron changed packed VRAM");
            else reference=canonical;
        }
        std::array<unsigned,512> actual_clut{};
        need(read_back(g_clut,sizeof actual_clut,actual_clut.data()) && actual_clut==canon_clut,"canonical CLUT bytes changed");
    }
    apron_feedback_batches(indices,early,aw,ah);
    std::cout<<"Qmap native apron: both edges, T8/T8H/T4HL, independent mixed-context admission, source RGBA/fog, "
                "ordered palettes, modulated alpha/depth, source-over and canonical VRAM isolation\n";
    return 0;
}
}
}

int main(int argc,char **argv) try {
    if(argc==1 || (argc==2 && std::string_view(argv[1])=="1281x721"))
        return ps2::gs::gpu::apron_run(1281,721);
    if(argc==2 && std::string_view(argv[1])=="1280x720")
        return ps2::gs::gpu::apron_run(1280,720);
    if(argc==2 && std::string_view(argv[1])=="2560x1440")
        return ps2::gs::gpu::apron_run(2560,1440);
    throw std::runtime_error("expected one of: 1280x720, 1281x721, 2560x1440");
}
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
