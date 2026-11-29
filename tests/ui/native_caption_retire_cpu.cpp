// Verbatim production write cases, vertex/kick and native retirement below.
// Record the actual submissions at the WGPU boundary; no GPU execution here.
#include "../gs_retire_draw_fixture.hpp"
#include "at1_native_ui.hpp"
#include "at1_caption_transport.hpp"
#include "at1_scene_fade.hpp"

#include "at1_native_ui_bridge.hpp"
#include <array>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
namespace ps2::gs {
State g_state{}; std::uint64_t g_writes[128]{},g_primitives{};
std::uint32_t g_setup_generation{};
const char *g_gsseq=nullptr;

unsigned palette_reads=0;
std::uint64_t last_tex0{},last_texclut{};
namespace trace {
unsigned g_frame=0,g_number=0;
bool traced(unsigned){return false;}
bool g_any=false;
void observe_draw(const State &,int){throw std::runtime_error("unexpected draw tracing");}
}
namespace gpu {

void load_clut(std::uint64_t tex0,std::uint64_t texclut){++palette_reads;last_tex0=tex0;last_texclut=texclut;}
}
#define PS2_GPU
#include "native_caption_retire.inc"
std::uint64_t g_native_ui_accepted=0,g_native_ui_refused=0;
std::uint64_t g_native_packets_rendered=0,g_native_prompts_rendered=0;
namespace external { bool selected(){return false;} }
namespace gif { bool native_ui_render_ready(){return true;} bool native_packet_render_ready(bool){return true;} }
namespace gpu {
bool accepted=true,validate_bridge=false;unsigned calls=0;State before{};
std::vector<State> ordered_before;unsigned ordered_index=0;
bool draw_native_ui(const State &s,const at1::native_ui::Canvas&canvas,const char ** = nullptr){
    ++calls;const auto &expected=ordered_before.empty()?before:ordered_before.at(ordered_index++);if(std::memcmp(&s,&expected,sizeof s))throw std::runtime_error("retirement before GPU acceptance");native_ui_bridge::Target target;return accepted&&(!validate_bridge||native_ui_bridge::admit(s,canvas,target));
}
}
#include "native_caption_render.inc"
#undef PS2_GPU
}
namespace ps2::gs::scene_fade {
bool render() { throw std::runtime_error("unexpected scene fade"); }
}
namespace ps2::gif {
namespace fade = gs::scene_fade;
#include "native_caption_gif.inc"
}
int main(){try{
    using namespace ps2::gs;unsigned checks=0;auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("caption retire "+std::to_string(checks));};
    std::mt19937 random(114704);
    auto xyz=[](unsigned x,unsigned y,unsigned z){return std::uint64_t(x)|(std::uint64_t(y)<<16)|(std::uint64_t(z)<<32);};
    at1::native_ui::Canvas c;c.x=10;c.y=20;c.width=50;c.height=20;c.rgba.resize(1000,0x80ffffff);c.textured_state=true;
    for(unsigned n=0;n<1024;++n){
        State initial;auto *bytes=reinterpret_cast<unsigned char*>(&initial);
        for(unsigned i=0;i<sizeof initial;++i)bytes[i]=std::uint8_t(random());
        initial.count=n%4;
        std::array<std::uint64_t,128> initial_writes;for(auto &v:initial_writes)v=random();
        auto reset=[&]{g_state=initial;std::copy(initial_writes.begin(),initial_writes.end(),g_writes);g_primitives=934;g_setup_generation=511;legacy_draws=palette_reads=0;};
        auto &t=c.texture_tail;
        t.tex0=(std::uint64_t(random())<<32|random())&((1ull<<61)-1);
        t.rgbaq=std::uint64_t(random())<<32|((1+random()%128)<<24)|(random()&0xffffffu);
        t.uv0=random()&0x3fff3fffu;t.uv1=random()&0x3fff3fffu;
        const auto depth=random();t.xyz0=xyz(1728*16+1,1824*16+2,depth);t.xyz1=xyz(1728*16+801,1824*16+322,depth);
        check(at1::native_ui::valid(c));reset();
        std::uint64_t packet[]{1ull|(1ull<<15)|(1ull<<58)|(8ull<<60),0xf5353160,
            0x156,t.tex0,t.rgbaq,t.uv0,t.xyz0,t.uv1,t.xyz1,random()};
        ps2::gif::Path path;ps2::gif::Sink sink;
        ps2::gif::walk(path,reinterpret_cast<const std::uint8_t*>(packet),5,sink);
        check(!path.active);State expected=g_state;std::array<std::uint64_t,128>writes;std::copy_n(g_writes,128,writes.begin());
        check(legacy_draws==1&&palette_reads==0);auto primitives=g_primitives,gen=std::uint64_t(g_setup_generation);
        reset();retire_native_texture(c);
        check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);
        check(legacy_draws==0&&palette_reads==0);
        // Actual DMA-side registry + actual GIF walker + actual GPU consumer
        // and GS retirement, with controlled raster acceptance only.
        at1::native_packets::reset();at1::native_packets::Message message;
        auto bytes80=std::span<const std::uint8_t,80>(reinterpret_cast<const std::uint8_t*>(packet),80);
        check(at1::native_packets::stage(0,bytes80,c));check(at1::native_packets::seal(0,bytes80,message));
        reset();gpu::before=initial;gpu::before.q=1.0f;gpu::accepted=true;
        at1::native_ui::packet_consumer::consume.store(consume_native_packet);
        ps2::gif::Path native_path;ps2::gif::NativeSink native_sink;native_sink.path=3;native_sink.native_batch=message.packet.data();native_sink.native_claims=std::span(message.claims).first(message.claim_count);
        ps2::gif::walk(native_path,message.packet.data(),5,native_sink);
        check(!native_path.active && native_path.loop==1 && native_path.reg==0);
        check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);
        check(legacy_draws==0&&palette_reads==0);
        at1::native_ui::Canvas stale;check(!at1::native_packets::take(message.claims[0].token,std::span<const std::uint8_t,80>(message.packet.data(),80),stale));
        // Three true native retirements within one uninterrupted actual GIF
        // walk, each seeing the original predecessor's full GS state.
        std::array<std::uint8_t,240> batch{};
        for(unsigned i=0;i<3;++i)std::copy(bytes80.begin(),bytes80.end(),batch.begin()+i*80);
        reset();gpu::ordered_before.clear();gpu::ordered_index=0;ps2::gif::Path original_multi;ps2::gif::Sink original_sink;
        for(unsigned i=0;i<3;++i){auto before=g_state;before.q=1.0f;gpu::ordered_before.push_back(before);
            ps2::gif::walk(original_multi,batch.data()+i*80,5,original_sink);}
        expected=g_state;std::copy_n(g_writes,128,writes.begin());primitives=g_primitives;gen=g_setup_generation;
        check(legacy_draws==3);at1::native_packets::reset();
        for(unsigned i=0;i<3;++i)check(at1::native_packets::stage(i*80,bytes80,c));
        check(at1::native_packets::seal(0,batch,message));check(message.claim_count==3);
        reset();ps2::gif::Path native_multi;native_sink.native_batch=message.packet.data();native_sink.native_claims=std::span(message.claims).first(message.claim_count);
        ps2::gif::walk(native_multi,message.packet.data(),15,native_sink);
        check(gpu::ordered_index==3);check(!std::memcmp(&g_state,&expected,sizeof(State)));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_primitives==primitives&&g_setup_generation==gen);check(legacy_draws==0&&palette_reads==0);
        gpu::ordered_before.clear();

    }
    auto good=c;
    auto reject=[&](auto mutate){auto bad=good;mutate(bad);check(!at1::native_ui::valid(bad));};
    reject([](auto &v){v.sprite_state=true;});reject([](auto &v){v.glyph_mode=true;});
    for(unsigned cld=2;cld<8;++cld)reject([&](auto &v){v.texture_tail.tex0|=std::uint64_t(cld)<<61;});
    reject([](auto &v){v.texture_tail.rgbaq&=~0xff000000ull;});
    reject([](auto &v){v.texture_tail.rgbaq|=0xff000000ull;});
    reject([](auto &v){v.texture_tail.uv0|=1ull<<63;});reject([](auto &v){v.texture_tail.uv1|=1ull<<14;});
    reject([](auto &v){v.texture_tail.xyz1=v.texture_tail.xyz0;});
    reject([](auto &v){v.texture_tail.xyz1^=1ull<<32;});
    g_state={};g_state.prmodecont=1;auto &ctx=g_state.ctx[0];ctx.alpha=0x44;ctx.zbuf=1ull<<32;
    ctx.frame=10ull<<16;ctx.xyoffset=1728*16ull|(1824*16ull<<32);ctx.scissor=639ull<<16|447ull<<48;ctx.tex0=c.texture_tail.tex0;
    gpu::native_ui_bridge::Target target;check(gpu::native_ui_bridge::admit(g_state,c,target));
    auto safe=g_state;
    auto reject_state=[&](auto mutate){auto bad=safe;mutate(bad);check(!gpu::native_ui_bridge::admit(bad,c,target));};
    reject_state([](auto &s){s.ctx[0].alpha=0;});
    reject_state([](auto &s){s.pabe=1;});reject_state([](auto &s){s.ctx[0].fba=1;});
    reject_state([](auto &s){s.ctx[0].test=1;});reject_state([](auto &s){s.ctx[0].test=0x4000;});
    reject_state([](auto &s){s.ctx[0].zbuf=0;});reject_state([](auto &s){s.ctx[0].test=1<<16;});
    // First native caption after ANY previous atlas/CLD, through actual bridge,
    // GIF callback and retirement. A subsequent normal sprite must retain the
    // same new TEX0/setup generation and CLUT state as two original sprites.
    gpu::validate_bridge=true;
    for(unsigned old_cld=0;old_cld<8;++old_cld)for(unsigned sample=0;sample<16;++sample){
        auto initial=safe;initial.ctx[0].tex0=((std::uint64_t(random())<<32|random())&((1ull<<61)-1))|(std::uint64_t(old_cld)<<61);

        auto reset=[&]{g_state=initial;std::fill_n(g_writes,128,0);g_primitives=0;g_setup_generation=100;legacy_draws=palette_reads=0;};
        const auto&t=c.texture_tail;std::array<std::uint64_t,10> packet{0x8400000000008001ull,0xf5353160ull,0x156,t.tex0,t.rgbaq,t.uv0,t.xyz0,t.uv1,t.xyz1,0};
        auto next=packet;next[3]^=1;
        reset();ps2::gif::Path original_path;ps2::gif::Sink original_sink;
        ps2::gif::walk(original_path,reinterpret_cast<const std::uint8_t*>(packet.data()),5,original_sink);
        ps2::gif::walk(original_path,reinterpret_cast<const std::uint8_t*>(next.data()),5,original_sink);
        const auto expected=g_state;std::array<std::uint64_t,128> writes;std::copy_n(g_writes,128,writes.begin());const auto generation=g_setup_generation;const auto primitives=g_primitives;
        check(legacy_draws==2&&palette_reads==0);
        reset();gpu::before=initial;gpu::before.q=1;gpu::accepted=true;at1::native_packets::reset();at1::native_packets::Message message;
        const auto bytes=std::span<const std::uint8_t,80>(reinterpret_cast<const std::uint8_t*>(packet.data()),80);
        check(at1::native_packets::stage(0,bytes,c));check(at1::native_packets::seal(0,bytes,message));
        ps2::gif::Path native_path;ps2::gif::NativeSink sink;sink.path=3;sink.native_batch=message.packet.data();sink.native_claims=std::span(message.claims).first(message.claim_count);
        ps2::gif::walk(native_path,message.packet.data(),5,sink);
        check(legacy_draws==0&&palette_reads==0);check(g_state.ctx[0].tex0==t.tex0);
        ps2::gif::walk(native_path,reinterpret_cast<const std::uint8_t*>(next.data()),5,original_sink);
        check(legacy_draws==1&&palette_reads==0);check(!std::memcmp(&g_state,&expected,sizeof expected));
        check(std::equal(writes.begin(),writes.end(),g_writes));check(g_setup_generation==generation&&g_primitives==primitives);
        for(unsigned cld=2;cld<8;++cld){auto bad=c;bad.texture_tail.tex0|=std::uint64_t(cld)<<61;auto same=safe;same.ctx[0].tex0=bad.texture_tail.tex0;check(!gpu::native_ui_bridge::admit(same,bad,target));}
    }
    // Captured retail AT_BATTLE state, including the original CLD=1
    // PSMT8H palette load and fractional 16:9 HP geometry.
    auto retail = safe;
    retail.ctx[0].frame=0x10a008c;
    retail.ctx[0].test=0x30000;
    retail.ctx[0].zbuf=0x10a000118ull;
    auto hp = at1::native_ui::Canvas{541,355,20,14,std::vector<std::uint32_t>(20*14,0x80ffffff)};
    hp.textured_state = true;
    hp.texture_tail={0x20058505e1b12000ull,0x80808080ull,3080ull|(1368ull<<16),
        3496ull|(1592ull<<16),xyz(36316,34864,0),xyz(36628,35088,0)};
    check(gpu::native_ui_bridge::admit(retail,hp,target));
    const auto alias_bp = target.bp + ((unsigned(hp.y)/32)*target.bw + unsigned(hp.x)/64)*32;
    auto bad = hp;
    bad.texture_tail.tex0=(hp.texture_tail.tex0 & ~(0x3fffull<<37)) | (std::uint64_t(alias_bp)<<37);
    const char *reason = nullptr;
    check(!gpu::native_ui_bridge::admit(retail,bad,target,&reason) && std::string_view(reason)=="source-clut-alias");
    bad=hp;bad.texture_tail.tex0|=1ull<<55;
    check(!gpu::native_ui_bridge::admit(retail,bad,target,&reason) && std::string_view(reason)=="source-clut-layout");
    bad=hp;bad.texture_tail.tex0|=0x3fffull<<37;
    check(!gpu::native_ui_bridge::admit(retail,bad,target,&reason) && std::string_view(reason)=="source-clut-wrap");
    g_state=retail;palette_reads=0;retire_native_texture(hp);
    check(palette_reads==1 && last_tex0==hp.texture_tail.tex0 && last_texclut==retail.texclut && g_state.ctx[0].tex0==last_tex0);
    // The CT32 CSM1 CLUT16 and the preceding CLUT256 must each submit
    // their original format to the GPU owner, not an emulated CPU palette.
    auto ring = at1::native_ui::Canvas{197,163,91,23,std::vector<std::uint32_t>(91*23,0x80ffffff)};
    ring.textured_state = true;
    ring.texture_tail = {0x20057a461e408900ull,0x80808080ull,8ull|(8ull<<16),1464ull|(376ull<<16),
        xyz(30800,31792,0),xyz(32256,32160,0)};
    check(gpu::native_ui_bridge::admit(retail,ring,target));
    g_state=retail;
    palette_reads=0;
    retire_native_texture(ring);
    check(palette_reads==1 && last_tex0==ring.texture_tail.tex0 && last_texclut==retail.texclut && g_state.ctx[0].tex0==last_tex0);
    const auto ring_alias_bp = target.bp + ((unsigned(ring.y)/32)*target.bw + unsigned(ring.x)/64)*32;
    ring.texture_tail.tex0 = (ring.texture_tail.tex0 & ~(0x3fffull<<37)) | (std::uint64_t(ring_alias_bp)<<37);
    check(!gpu::native_ui_bridge::admit(retail,ring,target,&reason) && std::string_view(reason)=="source-clut-alias");

    // The palette read stays original when an authenticated caption replaces
    // only the draw. Exercise distinct texture PSM and palette CPSM fields.
    for (auto format : {PSMCT32, PSMCT16, PSMCT16S}) {
        auto caption = hp;
        caption.texture_tail.tex0 = (hp.texture_tail.tex0 & ~((63ull<<20)|(15ull<<51))) |
            (std::uint64_t(PSMT4HH)<<20) | (std::uint64_t(format)<<51);
        check(gpu::native_ui_bridge::admit(retail,caption,target));
        const auto saved = caption.texture_tail.tex0;
        caption.texture_tail.tex0 = (saved & ~(0x3fffull<<37)) | (std::uint64_t(alias_bp)<<37);
        check(!gpu::native_ui_bridge::admit(retail,caption,target,&reason) && std::string_view(reason)=="source-clut-alias");
        caption.texture_tail.tex0 = saved;
        // CSM2: a row on the following palette page, with a different CSA.
        // Nothing in the native caption itself consumes the palette.
        auto linear = retail;
        const unsigned row = format == PSMCT32 ? 32u : 64u;
        linear.texclut = 4ull | (4ull<<6) | (std::uint64_t(row)<<12);
        caption.texture_tail.tex0 |= (1ull<<55) | (7ull<<56);
        check(gpu::native_ui_bridge::admit(linear,caption,target));
        const auto save_linear = caption.texture_tail.tex0;
        caption.texture_tail.tex0 = (save_linear & ~(0x3fffull<<37)) | (std::uint64_t(alias_bp-5*32)<<37);
        check(!gpu::native_ui_bridge::admit(linear,caption,target,&reason) && std::string_view(reason)=="source-clut-alias");
        caption.texture_tail.tex0 = save_linear | (0x3fffull<<37);
        check(!gpu::native_ui_bridge::admit(linear,caption,target,&reason) && std::string_view(reason)=="source-clut-wrap");
        caption.texture_tail.tex0 = save_linear;
        g_state = linear;
        palette_reads = 0;
        retire_native_texture(caption);
        check(palette_reads == 1 && last_tex0 == save_linear && last_texclut == linear.texclut);
    }

    // Send the T4HH sidecar through actual GIF consumption on both sides of
    // the alias guard. Both paths keep the exact load and GS state; only the
    // disjoint case may retire the original raster kick.
    for (bool alias : {false, true}) {
        auto high = hp;
        auto &t = high.texture_tail;
        t.tex0 = (t.tex0 & ~(63ull<<20)) | (std::uint64_t(PSMT4HH)<<20);
        if (alias) t.tex0 = (t.tex0 & ~(0x3fffull<<37)) | (std::uint64_t(alias_bp)<<37);
        const std::array<std::uint64_t,10> packet{0x8400000000008001ull,0xf5353160ull,0x156,t.tex0,t.rgbaq,t.uv0,t.xyz0,t.uv1,t.xyz1,0};
        const auto *bytes = reinterpret_cast<const std::uint8_t *>(packet.data());
        const auto reset = [&] { g_state = retail; palette_reads = legacy_draws = 0; };
        reset();
        ps2::gif::Path plain;
        ps2::gif::Sink original;
        ps2::gif::walk(plain,bytes,5,original);
        const auto expected = g_state;
        check(legacy_draws == 1 && palette_reads == 1 && last_tex0 == t.tex0);
        reset();
        gpu::before = retail; gpu::before.q = 1;
        at1::native_packets::reset();
        at1::native_packets::Message message;
        check(at1::native_packets::stage(0,std::span<const std::uint8_t,80>(bytes,80),high));
        check(at1::native_packets::seal(0,std::span<const std::uint8_t>(bytes,80),message) && message.claim_count == 1);
        ps2::gif::Path claimed;
        ps2::gif::NativeSink sink;
        sink.path = 3; sink.native_batch = message.packet.data(); sink.native_claims = std::span(message.claims).first(1);
        ps2::gif::walk(claimed,message.packet.data(),5,sink);
        check(legacy_draws == unsigned(alias) && palette_reads == 1 && last_tex0 == t.tex0);
        check(!std::memcmp(&g_state,&expected,sizeof expected));
    }

    gpu::validate_bridge=false;
    g_state=safe;gpu::before=g_state;gpu::accepted=false;auto original_state=g_state;
    check(!render_native_ui(c));check(!std::memcmp(&original_state,&g_state,sizeof g_state));
    gpu::accepted=true;check(render_native_ui(c));check(g_state.prim==0x156&&g_state.count==0&&g_state.q==1.0f);
    gpu::before=g_state;const auto calls=gpu::calls;trace::g_any=true;
    check(!render_native_ui(c)&&gpu::calls==calls);trace::g_any=false;g_gsseq="1";
    check(!render_native_ui(c)&&gpu::calls==calls);g_gsseq=nullptr;
    std::cout<<"{\"checks\":"<<checks<<",\"state_bytes\":"<<sizeof(State)<<",\"gpu_executed\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
