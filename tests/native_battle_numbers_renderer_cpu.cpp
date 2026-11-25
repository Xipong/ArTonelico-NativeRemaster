// Actual typed GPU admission, swizzle tables and material shadow. Only the
// final Canvas commit is recorded; shader readback has a separate WGPU gate.
#include "gpu.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_battle_text.hpp"
#include "at1_hd_textures.hpp"
#include "at1_hud_packets.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace ps2::gs {
State g_state{};
#include "hud_gs_tables.inc"
}
namespace ps2::gs::gpu {
std::vector<std::uint32_t> g_swizzle;
#include "hud_address_helpers.inc"
at1::hd::Consumer g_battle_probe(hd_locate);
namespace battle_numbers=at1::battle_numbers;
unsigned commits=0;
bool accepting=true;
at1::native_ui::Canvas owned;
State committed_state{};
std::uint64_t frame_count(){return 41;}
bool trace_number(std::uint64_t){return false;}
const at1::battle_text::Formats &battle_number_formats(){static const at1::battle_text::Formats f{};return f;}
unsigned g_clut_slot=1;
struct {bool active=false;}g_image;
struct {
    std::vector<unsigned> prims;
    unsigned fbp=0,fbw=10,fpsm=PSMCT24,zbp=0,zpsm=PSMZ32;
    int minx=0,miny=0,maxx=639,maxy=447;
    bool zwrite=false;
}g_batch;
#include "number_helpers.inc"
bool draw_native_ui(const State &s,const at1::native_ui::Canvas &c,const char **reason) {
    native_ui_bridge::Target target;
    if(!accepting){if(reason)*reason="controlled-commit-refusal";return false;}
    if(!native_ui_bridge::admit(s,c,target,reason))return false;
    ++commits;owned=c;committed_state=s;return true;
}
#include "number_consumer.inc"
}

namespace fixture {
using namespace ps2::gs;
using namespace ps2::gs::gpu;
namespace n=at1::battle_numbers;
unsigned checks=0;
void check(bool ok,const char *why){++checks;if(!ok)throw std::runtime_error(why);}
constexpr unsigned bp=8192,cbp=12288;
std::uint64_t texture(unsigned psm=PSMT8,unsigned cld=1) {
    return bp|(4ull<<14)|(std::uint64_t(psm)<<20)|(8ull<<26)|(7ull<<30)|(1ull<<34)|
        (std::uint64_t(cbp)<<37)|(std::uint64_t(cld)<<61);
}
std::shared_ptr<at1::resources::SourceCatalog> source() {
    std::vector<std::uint8_t> tim2(64+256*128+1024);
    const auto put=[&](unsigned at,std::uint64_t word,unsigned bytes){for(unsigned i=0;i<bytes;++i)tim2[at+i]=std::uint8_t(word>>(8*i));};
    std::memcpy(tim2.data(),"TIM2",4);tim2[4]=4;put(6,1,2);
    put(16,tim2.size()-16,4);put(20,1024,4);put(24,256*128,4);put(28,48,2);put(30,256,2);
    tim2[33]=1;tim2[34]=3;tim2[35]=5;put(36,256,2);put(38,128,2);put(40,texture(),8);
    for(unsigned i=0;i<256*128;++i)tim2[64+i]=std::uint8_t(i*17+i/256*7);
    for(unsigned i=0;i<256;++i)put(64+256*128+i*4,0x80323232,4);
    auto result=std::make_shared<at1::resources::SourceCatalog>();
    at1::resources::SourceAsset asset;
    asset.asset_id="typed-number-fixture";asset.container="fpack/battle.fp";
    asset.original_name="res/TIM/battle/AT_BATTLE.tm2.lzr";asset.tim2=std::move(tim2);
    result->assets.push_back(std::move(asset));return result;
}
void upload(unsigned psm,unsigned block,unsigned width,unsigned height,std::span<const std::uint8_t> bytes) {
    const auto bpp=psm==PSMCT32?32u:8u;
    const std::uint32_t record[11]{block,psm==PSMCT32?1u:4u,psm,0,0,width,0,width*height,0,0,bpp};
    g_battle_probe.upload(record,bytes);
}
void bind_source(const std::shared_ptr<const at1::resources::SourceCatalog> &owner,unsigned psm=PSMT8) {
    g_battle_probe.bind_sources(owner);g_battle_probe.reset();
    const auto atlas=at1::battle_glyphs::find_atlas(*owner);check(bool(atlas),"fixture atlas");
    upload(psm,bp,256,128,atlas->indices);upload(PSMCT32,cbp,16,16,atlas->palette);
    const std::uint32_t record[10]{0,1,cbp,PSMCT32,0,0,1,1,0,0};
    g_battle_probe.palette_load(record);
}
n::Sprite sprite(n::Glyph g,int x,int y) {
    const auto uv=[](unsigned u,unsigned v){return std::uint64_t(u*16+8)|(std::uint64_t(v*16+8)<<16);};
    const auto xyz=[](int a,int b){return std::uint64_t(unsigned(a+1728*16))|(std::uint64_t(unsigned(b+1824*16))<<16);};
    return {uv(g.u,g.v),xyz(x,y),uv(g.u+g.width,g.v+g.height),xyz(x+int(g.width*16),y+int(g.height*16))};
}
n::Draw draw(std::shared_ptr<const at1::resources::SourceCatalog> owner,bool burst=false,unsigned psm=PSMT8) {
    n::Draw result;result.owner=std::move(owner);result.frame=42;result.epoch=7;result.wide=true;
    result.row=burst?*n::percentage({*n::format(2520),485*16,156*16,16}):
        *n::pair({*n::format(1926),100*16,40*16,16},{*n::format(2617),145*16,40*16,16});
    if(burst)result.row.placement={{505*16,629*16,175*16},42,7};
    result.run_count=burst?2:3;
    unsigned position=0;
    for(unsigned i=0;i<result.run_count;++i) {
        auto &r=result.runs[i];r.tex0=texture(psm);r.numeric=burst?i==1:i!=1;
        r.count=r.numeric?(i==2?result.row.maximum.number.size:result.row.current.number.size):1;
        r.rgbaq=r.numeric?0xffffffff80808080ull:0x3f80000080808080ull;
        for(unsigned j=0;j<r.count;++j,++position) {
            const auto at=result.row.storage_position(position);
            r.sprites[j]=sprite(n::glyph(result.row.kind,result.row.scalar(at)),result.row.x(at),result.row.current.y);
        }
    }
    return result;
}
State state() {
    State s{};s.prmodecont=1;s.colclamp=1;
    auto &c=s.ctx[0];c.frame=10ull<<16|1ull<<24;c.xyoffset=1728*16ull|(1824*16ull<<32);
    c.scissor=639ull<<16|447ull<<48;c.alpha=0x44;c.zbuf=1ull<<32;c.test=0x30000;
    return s;
}
}

int main() try {
    using namespace fixture;
    build_tables();swizzle_tables(g_swizzle);
    at1::hud_packets::enabled=true;at1::hud_packets::epoch=7;
    auto catalog=source();bind_source(catalog);auto good=draw(catalog);auto s=state();
    check(battle_numbers_bridge::valid(good),"typed source contract");
    const auto refusal=[&](const n::Draw &d,const State &st) {
        const auto calls=commits;
        const auto probe=g_battle_probe.palette_observation();
        const auto before=st;
        const char *why=nullptr;
        check(!draw_battle_numbers(st,d,&why),"invalid native draw accepted");
        check(why!=nullptr,"refusal without reason");
        check(commits==calls,"refusal committed canvas");
        check(probe==g_battle_probe.palette_observation(),"refusal changed source or palette");
        check(!std::memcmp(&before,&st,sizeof st),"refusal changed GS state");
    };
    const auto reject_draw=[&](auto change){auto bad=good;change(bad);refusal(bad,s);};
    reject_draw([](auto &d){d.owner.reset();});reject_draw([](auto &d){d.asset=1;});
    reject_draw([](auto &d){++d.frame;});reject_draw([](auto &d){++d.epoch;});
    reject_draw([](auto &d){d.row.current.number.size=0;});
    reject_draw([](auto &d){d.row.current.number.size=99;});
    reject_draw([](auto &d){d.row.current.number.chars[0]='x';});
    reject_draw([](auto &d){d.row.current.step=12;});reject_draw([](auto &d){++d.row.current.x;});
    reject_draw([](auto &d){d.run_count=4;});reject_draw([](auto &d){++d.runs[0].count;});
    reject_draw([](auto &d){d.runs[1].numeric=true;});reject_draw([](auto &d){d.runs[0].rgbaq^=1ull<<32;});
    reject_draw([](auto &d){d.runs[0].rgbaq=std::uint32_t(d.runs[0].rgbaq);});
    reject_draw([](auto &d){d.runs[1].rgbaq^=1;});reject_draw([](auto &d){++d.runs[2].tex0;});
    reject_draw([](auto &d){++d.runs[0].sprites[0].uv0;});
    reject_draw([](auto &d){d.runs[1].sprites[0].xyz0|=1ull<<32;});
    const auto reject_state=[&](auto change){auto bad=s;change(bad);refusal(good,bad);};
    reject_state([](auto &v){v.dthe=1;});reject_state([](auto &v){v.colclamp=0;});
    reject_state([](auto &v){v.ctx[0].clamp=1;});reject_state([](auto &v){v.ctx[0].tex1=0x20;});
    reject_state([](auto &v){v.ctx[0].frame^=1ull<<24;});reject_state([](auto &v){v.ctx[0].zbuf=0;});
    g_image.active=true;refusal(good,s);g_image.active=false;
    g_batch.prims={1};g_batch.fbp=bp;g_batch.fbw=4;g_batch.maxx=255;g_batch.maxy=127;
    refusal(good,s);
    g_batch.fbp=0;g_batch.zbp=bp;g_batch.zwrite=true;
    refusal(good,s);g_batch.prims.clear();g_batch.zwrite=false;
    auto alias=s;alias.ctx[0].frame|=cbp/32-11;
    refusal(good,alias); // the native canvas would overwrite its future CLUT
    alias=s;alias.ctx[0].frame|=bp/32-11;
    refusal(good,alias); // the native canvas would overwrite later run indices
    accepting=false;refusal(good,s);accepting=true;
    check(draw_battle_numbers(s,good),"valid native HP/MP refused");
    check(owned.x==100 && owned.y==40 && owned.width==81 && owned.height==14,"native HP/MP geometry");
    check(owned.rgba.size()==81*14 && owned.textured_state && !owned.wide_origin,"owned numeric canvas");
    check(owned.texture_tail.rgbaq==0xffffffff80808080ull,"opaque numeric RGBAQ sign extension");
    auto faded=good;
    for(auto &run:faded.runs)run.rgbaq=run.numeric?0x60808080ull:0x3f80000060808080ull;
    check(draw_battle_numbers(s,faded) && owned.texture_tail.rgbaq==0x60808080ull,"faded numeric RGBAQ upper half");
    check(std::all_of(owned.rgba.begin(),owned.rgba.end(),[](auto p){return (p>>24)<=96;}),"native fade opacity changed");
    faded.runs[0].rgbaq|=0xffffffff00000000ull;
    refusal(faded,s);
    auto malformed=owned;malformed.wide_origin=std::array{0,0};malformed.width=0x80000000u;
    check(!at1::native_ui::valid(malformed),"oversized placement arithmetic");
    auto different_alpha=s;different_alpha.ctx[0].alpha=0;
    check(draw_battle_numbers(different_alpha,good) && committed_state.ctx[0].alpha==0x44,"first numeric ALPHA owner");
    auto burst=draw(catalog,true);refusal(burst,different_alpha);
    check(draw_battle_numbers(s,burst),"valid Burst refused");
    check(owned.x==485 && owned.y==156 && owned.wide_origin==std::optional(std::array{531,151}),"canonical/native origin separation");
    ++burst.row.placement.epoch;
    check(draw_battle_numbers(s,burst) && !owned.wide_origin,"stale placement moved native scene");
    burst=draw(catalog,true);burst.wide=false;
    check(draw_battle_numbers(s,burst) && !owned.wide_origin,"classic source moved wide scene");
    // CLD=1 compares the prospective palette, not the currently latched copy.
    const auto atlas=*at1::battle_glyphs::find_atlas(*catalog);
    auto changed=std::vector<std::uint8_t>(atlas.palette.begin(),atlas.palette.end());changed[0]^=1;
    upload(PSMCT32,cbp,16,16,changed);refusal(good,s);
    auto latched=good;for(auto &r:latched.runs)r.tex0&=~(7ull<<61);
    check(draw_battle_numbers(s,latched),"CLD=0 ignored its latched palette");
    upload(PSMCT32,cbp,16,16,atlas.palette);
    auto indices=std::vector<std::uint8_t>(atlas.indices.begin(),atlas.indices.end());indices.back()^=1;
    upload(PSMT8,bp,256,128,indices);refusal(good,s);
    upload(PSMT8,bp,256,128,atlas.indices);
    const auto last=hd_locate(PSMT8,bp,4,255,127);
    g_battle_probe.invalidate(last.word*4,last.word*4+4);refusal(good,s);
    bind_source(catalog,PSMT8H);auto high=draw(catalog,false,PSMT8H);
    check(draw_battle_numbers(s,high),"T8H typed source refused");
    const auto pixels=owned.rgba;
    std::weak_ptr<const at1::resources::SourceCatalog> lifetime=catalog;
    g_battle_probe.bind_sources(nullptr);high.owner.reset();good.owner.reset();
    latched.owner.reset();burst.owner.reset();faded.owner.reset();catalog.reset();
    check(lifetime.expired() && owned.rgba==pixels,"accepted canvas retained borrowed source bytes");
    std::cout<<"{\"checks\":"<<checks<<",\"game_launched\":false}\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
