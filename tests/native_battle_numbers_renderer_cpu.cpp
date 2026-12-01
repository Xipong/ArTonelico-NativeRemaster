// Actual typed admission and composition from the command's owned atlas.
// Record the final Canvas commit; shader readback has a separate WGPU gate.
#include "gpu.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_battle_text.hpp"
#include "at1_hud_source.hpp"
#include "at1_encounter_hud_qa.hpp"
#include "at1_window_ui.hpp"
#include "at1/scene_stream.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "render/queue.hpp"
#include <cstring>
#include <variant>
#include <iostream>
#include <stdexcept>

std::uint64_t ps2::renderer::input_source_frame() noexcept {return 42;}
std::uint64_t ps2::frame_count() {return 49;} // EE already issued later work.

namespace ps2::renderer::gpu {
namespace battle_numbers=at1::battle_numbers;
unsigned commits=0;
bool accepting=true;
at1::native_ui::Canvas owned;
State committed_state{};
native_ui_bridge::Target committed_target{};
bool trace_number(std::uint64_t){return false;}
const at1::battle_text::Formats &battle_number_formats(){static const at1::battle_text::Formats f{};return f;}
#include "number_helpers.inc"
bool draw_native_ui(const State &s,const at1::native_ui::Canvas &c,const char **reason) {
    native_ui_bridge::Target target;
    if(!accepting){if(reason)*reason="controlled-commit-refusal";return false;}
    if(!native_ui_bridge::admit(s,c,target,reason))return false;
    ++commits;owned=c;committed_state=s;committed_target=target;return true;
}
#include "number_consumer.inc"
unsigned window_commits{};
bool resize_in_stage{};
bool draw_window_ui(const at1::window_ui::Canvas &canvas,const char **) {
    if(resize_in_stage)at1::window_ui::publish_display({1280,720,1280,720,9});
    if(!at1::window_ui::same_display(canvas.space.display,at1::window_ui::display()))return false;
    ++window_commits;return true;
}
bool prepend_authored_hud(const at1::window_ui::Canvas &canvas) {return draw_window_ui(canvas);}
}

namespace ps2::renderer {
namespace authored_scene {namespace transport=::at1::scene_transport;}
State g_state;
std::uint64_t g_native_ui_accepted{},g_native_ui_refused{};
unsigned retired_numbers{};
void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {
    ++retired_numbers;
    g_state.ctx[0].tex0=draw.runs[0].tex0;
}
#include "ordered_native_ui.inc"
}

namespace fixture {
using namespace ps2::renderer;
using namespace ps2::renderer::gpu;
namespace n=at1::battle_numbers;
unsigned checks=0;
void check(bool ok,const char *why){++checks;if(!ok)throw std::runtime_error(why);}
std::uint64_t texture(unsigned psm=PSMT8,unsigned cld=1) {
    return (4ull<<14)|(std::uint64_t(psm)<<20)|(8ull<<26)|(7ull<<30)|(1ull<<34)|
        (std::uint64_t(cld)<<61);
}
std::uint32_t palette_color(unsigned index,unsigned revision=0) {
    return 0x323232u|((1+(index*13+revision*29)%128)<<24);
}
std::uint32_t atlas_pixel(unsigned x,unsigned y,unsigned revision=0) {
    const unsigned i=((y*256+x)*17+y*7)&255u;
    return palette_color((i&~24u)|((i&8u)<<1)|((i&16u)>>1),revision);
}
std::shared_ptr<at1::resources::SourceCatalog> source(unsigned revision=0) {
    std::vector<std::uint8_t> tim2(64+256*128+1024);
    const auto put=[&](unsigned at,std::uint64_t word,unsigned bytes){for(unsigned i=0;i<bytes;++i)tim2[at+i]=std::uint8_t(word>>(8*i));};
    std::memcpy(tim2.data(),"TIM2",4);tim2[4]=4;put(6,1,2);
    put(16,tim2.size()-16,4);put(20,1024,4);put(24,256*128,4);put(28,48,2);put(30,256,2);
    tim2[33]=1;tim2[34]=3;tim2[35]=5;put(36,256,2);put(38,128,2);put(40,texture(),8);
    for(unsigned i=0;i<256*128;++i)tim2[64+i]=std::uint8_t(i*17+i/256*7);
    for(unsigned i=0;i<256;++i)put(64+256*128+i*4,palette_color(i,revision),4);
    auto result=std::make_shared<at1::resources::SourceCatalog>();
    at1::resources::SourceAsset asset;
    asset.asset_id="typed-number-fixture";asset.container="fpack/battle.fp";
    asset.original_name="res/TIM/battle/AT_BATTLE.tm2.lzr";asset.tim2=std::move(tim2);
    result->assets.push_back(std::move(asset));return result;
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
    State s{};s.colclamp=1;
    auto &c=s.ctx[0];c.frame=10ull<<16|1ull<<24;c.xyoffset=1728*16ull|(1824*16ull<<32);
    c.native_color=0xbadc001;c.native_depth=0xbadd001;c.native_width=640;c.native_height=448;
    c.scissor=639ull<<16|447ull<<48;c.alpha=0x44;c.zbuf=1ull<<32;c.test=0x30000;
    return s;
}
void queued_ui() {
    namespace q=ps2::renderer::queue;
    namespace win=at1::window_ui;
    q::render().start(4096);
    q::render().hold();
    g_state=state();
    const auto prior=commits;
    const auto consume=[&] {
        q::Header header{};
        const std::uint8_t *payload{};
        check(q::render().peek(header,payload) && header.type==q::kNativeUi,"missing ordered UI operation");
        q::role()=q::Role::Render;
        consume_native_ui(header,payload);
        q::render().pop(header);
        q::role()=q::Role::Emulation;
    };
    {
        auto queued=draw(source());
        check(submit_battle_numbers(queued),"owned numeric publication");
    }
    {
        at1::native_ui::Canvas canvas{3,4,1,1,{0x80444444}};
        check(submit_native_ui(std::move(canvas)),"owned dense canvas publication");
    }
    win::publish_display({1280,720,1280,720,8});
    const auto window=[] {
        win::Canvas canvas;canvas.space=win::space();
        canvas.frame=42;canvas.owner_epoch=7;canvas.fills.push_back({{0,0,8,8}});
        return canvas;
    };
    check(submit_window_ui(window()),"owned window canvas publication");
    check(q::render().empty() && commits==prior && !retired_numbers && !window_commits,
          "UI publication required a render receipt or forced a batch flush");
    q::render().flush();
    consume();
    check(commits==prior+1 && retired_numbers==1 && g_state.ctx[0].tex0==texture(),
          "owned numeric render did not retire its source material in order");
    consume();
    check(commits==prior+2 && owned.rgba==std::vector<std::uint32_t>{0x80444444} &&
          committed_state.ctx[0].tex0==texture(),"owned canvas lost pixels or observed pre-retirement state");
    consume();
    check(window_commits==1,"window publication did not stage");
    check(submit_window_ui(window()),"window publication before resizing");
    resize_in_stage=true;
    consume();
    check(window_commits==1,"obsolete window canvas staged across resize");
    check(submit_battle_numbers(draw(source())),"numeric publication before timeline reset");
    ps2::scene_source::world_epoch.fetch_add(1,std::memory_order_acq_rel);
    consume();
    check(commits==prior+2 && retired_numbers==1 && q::render().empty(),
          "obsolete timeline wrote numeric pixels or retired source material");
}
}

int main() try {
    using namespace fixture;
    at1::hud_source::enabled=true;at1::hud_source::epoch=7;
    auto catalog=source();auto good=draw(catalog);auto s=state();
    check(battle_numbers_bridge::valid(good),"typed source contract");
    const auto refusal=[&](const n::Draw &d,const State &st) {
        const auto calls=commits;
        const auto pixels=owned.rgba;
        const auto before=st;
        const char *why=nullptr;
        check(!draw_battle_numbers(st,d,&why),"invalid native draw accepted");
        check(why!=nullptr,"refusal without reason");
        check(commits==calls,"refusal committed canvas");
        check(pixels==owned.rgba,"refusal changed accepted canvas");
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
    reject_state([](auto &v){v.ctx[0].native_color=0;});
    reject_state([](auto &v){v.ctx[0].native_width=0;});
    reject_state([](auto &v){v.ctx[0].native_height=0;});
    reject_state([](auto &v){v.ctx[0].native_width=180;});
    reject_state([](auto &v){v.ctx[0].native_height=53;});
    at1::hud_source::Pair pending{};
    at1::hud_source::active=&pending;refusal(good,s);at1::hud_source::active=nullptr;
    const auto reject_source=[&](auto change) {
        auto invalid=source();change(*invalid);
        auto bad=draw(invalid);refusal(bad,s);
    };
    reject_source([](auto &v){v.assets[0].asset_id.clear();});
    reject_source([](auto &v){v.assets[0].container="another-package";});
    reject_source([](auto &v){v.assets[0].tim2.resize(63);});
    reject_source([](auto &v){v.assets[0].tim2.back()=129;});
    reject_source([](auto &v){v.assets.push_back(v.assets[0]);});
    accepting=false;refusal(good,s);accepting=true;
    check(draw_battle_numbers(s,good),"valid native HP/MP refused");
    check(owned.x==100 && owned.y==40 && owned.width==81 && owned.height==14,"native HP/MP geometry");
    check(owned.rgba.size()==81*14 && bool(owned.source_paint) && !owned.wide_origin,"owned numeric canvas");
    check(committed_target.color_resource==s.ctx[0].native_color &&
          committed_target.depth_resource==s.ctx[0].native_depth &&
          committed_target.width==640 && committed_target.height==448,"explicit native surface owner");
    // Independent atlas coordinates for 1926/2617, including the empty cell,
    // slash's last scanline and its one-cell overlap with the maximum.
    check(owned.rgba[0]==atlas_pixel(192,58) && owned.rgba[10]==atlas_pixel(202,71) &&
          owned.rgba[19]==atlas_pixel(202,58) && owned.rgba[28]==atlas_pixel(238,58),"current digits use owned atlas");
    check(owned.rgba[36]==0 && owned.rgba[13*81]==0 &&
          owned.rgba[13*81+37]==atlas_pixel(210,84),"stat padding and slash baseline");
    const auto slash_alpha=atlas_pixel(218,71)>>24, maximum_alpha=atlas_pixel(201,58)>>24;
    const auto overlap_alpha=slash_alpha+maximum_alpha-(slash_alpha*maximum_alpha+64)/128;
    check(owned.rgba[45]==(0x323232u|(overlap_alpha<<24)),"slash and maximum coverage overlap");
    check(owned.rgba[46]==atlas_pixel(202,58) && owned.rgba[54]==atlas_pixel(237,58) &&
          owned.rgba[63]==atlas_pixel(192,58) && owned.rgba[72]==atlas_pixel(183,71),"maximum digits use owned atlas");
    const auto original_pixels=owned.rgba;
    check(owned.source_paint->opacity==128,"opaque numeric source opacity");
    auto faded=good;
    for(auto &run:faded.runs)run.rgbaq=run.numeric?0x60808080ull:0x3f80000060808080ull;
    check(draw_battle_numbers(s,faded) && owned.source_paint->opacity==96,"faded numeric source opacity");
    check(std::all_of(owned.rgba.begin(),owned.rgba.end(),[](auto p){return (p>>24)<=96;}),"native fade opacity changed");
    check(owned.rgba[0]==((original_pixels[0]&0xffffffu)|(((original_pixels[0]>>24)*96/128)<<24)),"native fade sample");
    faded.runs[0].rgbaq|=0xffffffff00000000ull;
    refusal(faded,s);
    auto malformed=owned;malformed.wide_origin=std::array{0,0};malformed.width=0x80000000u;
    check(!at1::native_ui::valid(malformed),"oversized placement arithmetic");
    auto different_alpha=s;different_alpha.ctx[0].alpha=0;
    check(draw_battle_numbers(different_alpha,good) && committed_state.ctx[0].alpha==0x44,"first numeric ALPHA owner");
    auto burst=draw(catalog,true);refusal(burst,different_alpha);
    check(draw_battle_numbers(s,burst),"valid Burst refused");
    check(owned.x==485 && owned.y==156 && owned.wide_origin==std::optional(std::array{531,151}),"canonical/native origin separation");
    check(owned.width==98 && owned.height==22 && owned.rgba[0]==atlas_pixel(38,0) &&
          owned.rgba[19]==atlas_pixel(95,0) && owned.rgba[76]==0 &&
          owned.rgba[77]==atlas_pixel(190,0),"Burst digits and percentage use owned atlas");
    ++burst.row.placement.epoch;
    check(draw_battle_numbers(s,burst) && !owned.wide_origin,"stale placement moved native scene");
    burst=draw(catalog,true);burst.wide=false;
    check(draw_battle_numbers(s,burst) && !owned.wide_origin,"classic source moved wide scene");
    auto replacement=source(1);auto revised=draw(replacement);
    check(draw_battle_numbers(s,revised) && owned.rgba!=original_pixels &&
          owned.rgba[0]==atlas_pixel(192,58,1),"new command owns its changed palette");
    const auto accepted=owned;
    check(draw_battle_numbers(s,good) && owned.rgba==original_pixels,"original command retains its palette");
    check(accepted.rgba[0]==atlas_pixel(192,58,1),"accepted canvas changed with later owner");
    auto retained=good;for(auto &r:retained.runs)r.tex0&=~(7ull<<61);
    check(draw_battle_numbers(s,retained) && owned.rgba==original_pixels,"source control bits changed owned pixels");
    auto high=draw(catalog,false,PSMT8H);
    check(draw_battle_numbers(s,high),"T8H typed source refused");
    check(owned.rgba==original_pixels,"typed T8H changed owned atlas pixels");
    const auto pixels=owned.rgba;
    std::weak_ptr<const at1::resources::SourceCatalog> lifetime=catalog;
    high.owner.reset();good.owner.reset();
    retained.owner.reset();burst.owner.reset();faded.owner.reset();catalog.reset();
    check(lifetime.expired() && owned.rgba==pixels,"accepted canvas retained borrowed source bytes");
    queued_ui();
    std::cout<<"{\"checks\":"<<checks<<",\"game_launched\":false}\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
