#include "fixtures/ee_ram_only.hpp"
#include "native_ink_reference.hpp"
#include "retail_ee_ram.hpp"
#include "../native/at1_text_renderer.hpp"
// CPU-only native observer: actual generated instruction slices, controlled
// memory/font/cache/packet state. No game launch, fake native success or GS ack.
#include "../native/at1_text_overlay.cpp"
#include "fixtures/native_text_events.hpp"
#include "native_ui_text_fixture.hpp"
#include "ps2/generated.hpp"
#include "at1_input_prompts.hpp"
#include "at1_name_text.hpp"
#include <iostream>
#include <set>
using namespace ps2;
using namespace ps2::at1_text;
using ps2::text_fixture::text_event;
void check(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
void baseline(Cpu &c){c={};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=0x1800000;c.budget=5000000;}

namespace ui = ps2::at1_ui_text;

void seed_ui_fixture_metrics(NativeGlyphMetrics space) {
    for (auto ch : ui::state.glyphs)
        ui::state.metrics.emplace_back(translated_glyph_cp932(ch),ch==U' ' ? space : NativeGlyphMetrics{10,10});
    // Production configure indexes the measured metrics by encoded glyph pair.
    std::stable_sort(ui::state.metrics.begin(),ui::state.metrics.end(),
        [](const auto &a,const auto &b){return a.first<b.first;});
}
unsigned dialogue_budget=5000000, before_refusal_preempts{}, after_refusal_preempts{};
int dialogue_origin_x=111,dialogue_origin_y=188;
bool native_refusal_observed=false;
namespace ps2 {
bool preempt(Cpu &c){
    if(dialogue_budget==5000000)throw std::runtime_error("unexpected scheduler boundary");
    ++(native_refusal_observed?after_refusal_preempts:before_refusal_preempts);
    c.budget=dialogue_budget;return true;
}
void breakpoint(Cpu&,std::uint32_t pc){throw std::runtime_error("unexpected native breakpoint "+std::to_string(pc));}
std::uint32_t cfc2(Cpu&,std::uint32_t){throw std::runtime_error("unexecuted VU control boundary");}
}
namespace ps2::kernel {
bool allocate_text_blob(Cpu&,std::uint32_t,std::uint32_t,std::span<const TextProtectedSpan>,std::uint32_t&,std::string&) {
    throw std::runtime_error("unexecuted checked allocator boundary");
}
}
constexpr unsigned object_address=0x1700000,packet_context=0x1710000,packets=0x1720000;
constexpr unsigned field_context=0xade9c0;
namespace menu_draw_fixture {
namespace native = at1::native_ui;
unsigned flushes=0, draws=0;
bool accept=true, yield_flush=false;
char32_t refused_glyph{};
bool vary_inventory_advances=false;
unsigned dialogue_font_refusal=0;
native::Canvas presented;
std::u32string rasterized;
bool submit(native::Canvas canvas) {
    check(native::valid(canvas),"invalid native menu canvas");
    ++draws;presented=ink_reference::raster(canvas);
    if(!accept)native_refusal_observed=true;
    return accept;
}
bool raster(char32_t scalar, native::LabelGlyph &glyph) {
    rasterized.push_back(scalar);
    if (scalar==refused_glyph) { native_refusal_observed=true;return false; }
    auto tile=std::make_shared<native::HighGlyph>();
    if (scalar!=U' ') for (int y=12;y<76;++y)
        std::fill_n(tile->begin()+y*48+2,21,0xff);
    const int advance=vary_inventory_advances ? 33+int(scalar%53) : scalar>=0x3000?80:scalar==U' '?24:53;
    glyph={tile,native::high_ink_bounds(*tile),advance,76};
    return true;
}
bool incomplete_dialogue_font(char32_t scalar,native::LabelGlyph &glyph) {
    if(!raster(scalar,glyph))return false;
    if(scalar!=U'慟')return true;
    if(dialogue_font_refusal==1)return false;
    if(dialogue_font_refusal==2)glyph.tile.reset();
    if(dialogue_font_refusal==3)glyph.ink.x1=97;
    if(dialogue_font_refusal==4)throw std::bad_alloc{};
    return true;
}
}
void gen_menu_flush(Cpu &c,unsigned entry) {
    using namespace menu_draw_fixture;
    const auto ctx=c.r[4].w[0];
    check(entry==259 && (c.r[31].d[0]==0x13233c || c.r[31].d[0]==0x1324e0) &&
          (ctx==packet_context || ctx==field_context),
          "unexpected unit_0001 flush boundary");
    check(ld32(ctx+48)==4,"flush did not follow the queued chrome");
    ++flushes;
    st32(ctx+48,0); c.r[4].d[0]=0;c.r[5].d[0]=0;
    c.pc=yield_flush?0x106980u:c.r[31].w[0];
}
namespace gen { void fixture_menu_flush(Cpu &c,unsigned entry){gen_menu_flush(c,entry);} }
std::vector<unsigned> dialogue_packets;
bool record_dialogue_packets=false;
namespace gen {
void fixture_dialogue_packet(Cpu &c) {
    if(record_dialogue_packets) dialogue_packets.push_back(c.r[8].w[0]);
}
}
void call_native(Cpu &c,unsigned pc) {
    c.pc=pc;c.r[31].w[0]=0x1fff000;c.budget=5000000;
    for(unsigned turns=0;c.pc!=0x1fff000 && turns<10000;++turns)ps2::dispatch(c,0,0);
    check(c.pc==0x1fff000,"native did not reach sentinel");
}
void fresh(Cpu &c,unsigned source,unsigned n=100) {
    baseline(c);c.r[29].w[0]=0x1800000;
    std::fill(g_ram+object_address,g_ram+object_address+180,0);
    c.r[4].w[0]=object_address;call_native(c,0x131a8c);
    st32(object_address,source);st16(object_address+22,352);st16(object_address+24,352);st8(object_address+30,n);
}
void prepare_cache(const ui::Target &t,unsigned derived_pair=0) {
    std::fill(g_ram+0xc2ead0,g_ram+0xc2ead0+210*4,0);
    unsigned index=0;std::set<unsigned> seen;
    const auto reserve=[&](unsigned pair){
        if(!seen.insert(pair).second)return;
        check(index<210,"fixture cache capacity");auto entry=0xc2ead0+index++*4;
        st8(entry,2);st8(entry+1,0);st16(entry+2,pair);
    };
    for(auto at:t.ordinary)reserve(t.target[at]*256u+t.target[at+1]);
    if(derived_pair)reserve(derived_pair);
    // Already resident cache/texture is controlled; this lane proves original
    // cache-hit draw packet construction, NOT font upload/actual GS texture.
    st8(0xa76fb2,0);st8(0xa76fb3,0);
    std::fill(g_ram+packet_context,g_ram+packet_context+256,0);
    std::fill(g_ram+packets,g_ram+packets+16384,0);
    st32(packet_context,packets);
}
#include "native_input_prompt_checks.hpp"

void draw_dialogue_tail(unsigned cap,bool hidden) {
    using namespace menu_draw_fixture;
    constexpr unsigned slot=0xc3fb98,text=slot+64,stack=0x1800000;
    Cpu c;
    st8(slot+19,hidden);st8(text+31,cap);
    st32(packet_context,packets);st32(packet_context+48,0);
    baseline(c);c.r[16].d[0]=slot;c.r[17].d[0]=packet_context;
    st32(stack+32,dialogue_origin_x);st32(stack+36,dialogue_origin_y);st64(stack+48,0);st64(stack+56,0);
    st64(stack+64,0x13e9c0); // Actual five-slot draw loop return.
    c.pc=0x13e864;c.budget=dialogue_budget;
    const auto run=[&] {
        for(unsigned turns=0;turns<10000;++turns) {
            c.pc&=~kUnwind;
            ps2::dispatch(c,0,0);
            if(c.pc==0x13e9c0)return;
        }
        throw std::runtime_error("dialogue did not resume within its execution budget");
    };
    run();
    check(c.pc==0x13e9c0 && c.r[29].w[0]==stack+80,"dialogue outer ABI drift");
}

// A mandatory admitted draw cannot recover by running the original writer.
template<class Draw>
bool rejected_native_dialogue(Draw draw) {
    try { draw(); }
    catch (const std::runtime_error &e) {
        if(std::string_view(e.what())!="admitted native dialogue ink refused; terminate session")throw;
        menu_draw_fixture::yield_flush=false;
        return true;
    }
    return false;
}

template<class Draw>
bool rejected_native_label(Draw draw,std::string_view reason) {
    try { draw(); }
    catch (const std::runtime_error &e) {
        if(std::string_view(e.what())!=reason)throw;
        return true;
    }
    return false;
}

void native_dialogue_transitions() {
    using namespace menu_draw_fixture;
    constexpr unsigned slot=0xc3fb98, text=slot+64, source=slot+244, stack=0x1800000;
    const std::uint8_t first[]{0x83,0x41,'C','R','C','L','R','E',0x83,0x43,0x83,0x45,0}; // ア / イウ
    const std::uint8_t next[]{0x83,0x47,0}; // エ
    const auto draw=draw_dialogue_tail;
    std::fill_n(g_ram+slot,480,0);
    st16(slot,1);st16(slot+28,80);st32(text,source);
    st8(text+4,16);st8(text+16,128);st8(text+17,128);st8(text+18,128);st8(text+19,64);
    st16(text+22,352);st16(text+24,352);st16(text+28,16);st8(text+30,24);
    st16(text+174,100);st16(text+176,100);
    std::copy(std::begin(first),std::end(first),g_ram+source);

    // Paired control executes the original glyph packet writer with a populated
    // bank. The candidate then runs with both that bank and texture disabled.
    ui::Target control;
    control.target.assign(std::begin(first),std::end(first));control.ordinary={0,8,10};
    prepare_cache(control);native::install(nullptr,nullptr);
    record_dialogue_packets=true;draw(3,false);
    check(dialogue_packets.size()==2 && ld32(packet_context)>packets,"original dialogue did not emit both glyph batches");
    const auto old_color=ld32(dialogue_packets[1]+32);
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    const auto color=rgb(old_color&255)|(rgb(old_color>>8&255)<<8)|
        (rgb(old_color>>16&255)<<16)|(old_color&0xff000000);
    const auto first_xy=ld32(dialogue_packets[0]+72),second_xy=ld32(dialogue_packets[1]+72);
    dialogue_packets.clear();
    prepare_cache(control);native::install(submit,nullptr);ui::label_font=ui::bundled_label_glyph;
    const auto unprepared_draws=draws;
    draw(3,false);
    check(dialogue_packets.size()==2 && ld32(packet_context)>packets && draws==unprepared_draws,
          "unprepared label face intercepted the original dialogue batch");
    dialogue_packets.clear();
    // FontList contains this real retail codepoint, but the shipped Mplus
    // face has no U+615F outline. Even before the trailing glyph is revealed,
    // the complete line must stay on the original packet writer.
    const std::uint8_t missing[]{0x83,0x41,'C','R','C','L','R','E',0x9c,0xd4,0};
    ui::Target missing_control;
    missing_control.target.assign(std::begin(missing),std::end(missing));missing_control.ordinary={0,8};
    std::copy(std::begin(missing),std::end(missing),g_ram+source);
    ui::label_font=incomplete_dialogue_font;dialogue_font_refusal=1;
    for(const auto cap:{1u,2u}) {
        prepare_cache(missing_control);rasterized.clear();
        draw(cap,false);
        check(dialogue_packets.size()==cap && ld32(packet_context)>packets && draws==unprepared_draws &&
              rasterized==U"ア慟","missing trailing glyph did not preserve the whole original dialogue");
        dialogue_packets.clear();
    }
    dialogue_font_refusal=0;
    std::copy(std::begin(first),std::end(first),g_ram+source);
    const auto original_font=ld32(0x58de80);
    const auto texture=ld64(0xadeb00);
    st32(0x58de80,0);st64(0xadeb00,0);
    std::fill_n(g_ram+0xc2ead0,210*4,0);
    native::install(submit,nullptr);ui::label_font=raster;
    const auto prior=draws;
    rasterized.clear();draw(0,false);
    check(draws==prior && rasterized==U"アイウ","zero-reveal tick emitted ink or omitted font admission");
    rasterized.clear();
    draw(1,false);
    check(draws==prior+1 && rasterized==U"アイウア" && ld32(packet_context)==packets,
          "first reveal did not exclusively submit the native glyph");
    const auto partial=presented;
    rasterized.clear();draw(3,false);
    check(draws==prior+2 && rasterized==U"アイウアイウ" && ld32(packet_context)==packets &&
          presented.y==partial.y && presented.height>partial.height+20,
          "full reveal did not preserve line breaks or bypass guest packet writer");
    check(std::find(presented.rgba.begin(),presented.rgba.end(),color)!=presented.rgba.end(),
          "original colour/opacity did not reach native ink");
    const auto journal=stack-2160+64;
    const auto journal_xy=[](unsigned record){return std::uint32_t(ld16(record+4))|(std::uint32_t(ld16(record+6))<<16);};
    check(journal_xy(journal)==first_xy && journal_xy(journal+10)==second_xy,
          "native glyph journal did not preserve original fixed16 positions");
    const auto old=presented;
    rasterized.clear();draw(3,true);
    check(draws==prior+2 && rasterized.empty(),"native layer leaked on original hide edge");
    std::copy(std::begin(next),std::end(next),g_ram+source); // Same slot/address, next line.
    draw(1,false);
    check(draws==prior+3 && rasterized==U"エエ" && presented.height==partial.height &&
          old.height!=presented.height && ld32(packet_context)==packets,
          "next line reused retained glyphs from the retired slot");
    st64(0xadeb00,texture);st32(0x58de80,original_font);
    control.target.assign(std::begin(next),std::end(next));control.ordinary={0};prepare_cache(control);
    accept=false;
    const bool rejected=rejected_native_dialogue([&]{draw(1,false);});
    accept=true;
    check(rejected && draws==prior+4 && ld32(packet_context)==packets && dialogue_packets.empty(),
          "admitted native refusal must terminate without original glyph packets");
    record_dialogue_packets=false;
    native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
    std::cout<<"DIALOGUE reveal_and_color=PASS hide_and_next=PASS flush_resume=PASS no_guest_packets=PASS missing_glyph_guest_packets=PASS mandatory_refusal=PASS\n";
}

void native_dialogue_font_admission() {
    using namespace menu_draw_fixture;
    constexpr unsigned slot=0xc3fb98,text=slot+64,source=slot+244,frame=0x1800000;
    constexpr ui::MenuCodepoint pairs[]={{0x8341,U'ア'},{0x9cd4,U'慟'}};
    // CP932 9CD4 is in the retail FontList, but U+615F is absent from the
    // bundled Mplus face. A valid first glyph must not admit the whole line.
    const std::uint8_t line[]{0x83,0x41,'C','R','C','L','R','E',0x9c,0xd4,0};
    std::fill_n(g_ram+slot,480,0);std::fill_n(g_ram+frame,2240,0);
    std::fill_n(g_ram+packet_context,104,0);
    st16(slot,1);st32(text,source);st8(text+4,16);
    st16(text+22,352);st16(text+24,352);st16(text+174,100);st16(text+176,100);
    st64(frame+2144,ui::dialogue_caller);st64(frame+2224,ui::dialogue_loop);
    st32(packet_context+48,4);
    std::copy(std::begin(line),std::end(line),g_ram+source);
    Cpu c{};baseline(c);c.r[29].w[0]=frame;c.r[16].w[0]=text;c.r[17].w[0]=packet_context;
    const auto before=c;
    native::install(submit,nullptr);ui::label_font=incomplete_dialogue_font;
    const auto prior=draws;
    for(dialogue_font_refusal=1;dialogue_font_refusal<=4;++dialogue_font_refusal) {
        st32(frame+2096,7);rasterized.clear();
        check(!ui::begin_dialogue(c,pairs),"unavailable dialogue glyph retired the original text");
        check(ld32(frame+2096)==7 && ld32(frame+ui::dialogue_mark)==0 &&
              ld32(packet_context+48)==4 && ld32(text)==source && draws==prior &&
              !std::memcmp(&c,&before,sizeof c),"font refusal changed guest batch, pointer or CPU");
        check(rasterized==U"ア慟","font admission did not check the complete active dialogue");
    }
    dialogue_font_refusal=0;rasterized.clear();
    check(ui::begin_dialogue(c,pairs) && ld32(frame+2096)==0 &&
          ld32(frame+ui::dialogue_mark)==ui::dialogue_signature && rasterized==U"ア慟",
          "complete font failed native dialogue admission");
    // Reusing the same source address for a supported next line must recover.
    dialogue_font_refusal=1;st8(source+2,0);rasterized.clear();
    check(ui::begin_dialogue(c,pairs) && rasterized==U"ア","next dialogue inherited a prior missing glyph");
    st32(frame+ui::dialogue_mark,0);dialogue_font_refusal=0;
    native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
    std::cout<<"DIALOGUE_FONT complete_line=PASS missing_tile=PASS invalid_ink=PASS allocation=PASS guest_unchanged=PASS next_line=PASS\n";
}

void native_dialogue_recovery() {
    using namespace menu_draw_fixture;
    constexpr unsigned slot=0xc3fb98,text=slot+64,source=slot+244;
    const std::uint8_t bytes[]{0x83,0x41,'C','R','C','L','R','E',0x83,0x43,
                              '1','X','C','L','N','R',0x83,0x45,0};
    ui::Target control;
    control.target.assign(std::begin(bytes),std::end(bytes));control.ordinary={0,8,16};
    struct Result { Bytes packets,text; std::uint32_t count; bool rejected{}; };
    const auto draw=[&](bool candidate,bool font_refusal,unsigned fade,bool measuring) {
        std::fill_n(g_ram+slot,480,0);
        st16(slot,1);st16(slot+28,80);st32(text,source);
        st8(text+4,16);st8(text+5,fade);st8(text+16,128);st8(text+17,128);st8(text+18,128);
        st8(text+19,64);st16(text+20,fade?4:0);
        st16(text+22,352);st16(text+24,352);st16(text+28,16);st8(text+30,24);
        st16(text+174,100);st16(text+176,100);
        std::copy(std::begin(bytes),std::end(bytes),g_ram+source);
        st8(0xa76fc0,measuring);
        prepare_cache(control);
        native::install(candidate?submit:nullptr,nullptr);
        ui::label_font=candidate?raster:ui::bundled_label_glyph;
        const auto before=draws,old_flushes=flushes;
        native_refusal_observed=false;before_refusal_preempts=after_refusal_preempts=0;
        accept=false;refused_glyph=font_refusal?U'イ':0;
        const unsigned expected=candidate && !font_refusal && !measuring;
        // An unavailable outline declines the whole line before publication.
        // The independent retail writer remains the source/art oracle.
        const bool rejected=rejected_native_dialogue([&]{
            draw_dialogue_tail(3,false);
        });
        check(rejected==bool(expected) && draws==before+expected,
              "mandatory dialogue did not reject exactly once");
        check(flushes==old_flushes,"native dialogue entered a retired graphics flush");
        check(!rejected || ld32(packet_context)==packets,
              "mandatory rejection entered the original glyph writer");
        if(!rejected)check(ui::state.scopes.empty(),"normal return left a translated scope active");
        else ui::state.scopes.clear(); // fixture-only isolation after simulated session termination
        if(dialogue_budget!=5000000 && expected)
            check(before_refusal_preempts && !after_refusal_preempts,
                  "bounded execution missed capture or entered stock replay");
        return Result{{g_ram+packets,g_ram+ld32(packet_context)},
                      {g_ram+text,g_ram+text+180},ld32(packet_context+48),rejected};
    };
    for(unsigned fade:{0u,1u,2u}) for(bool missing:{false,true}) {
        const auto original=draw(false,false,fade,false);
        const auto fallback=draw(true,missing,fade,false);
        if(missing) {
            check(!fallback.rejected && !original.packets.empty() && fallback.packets==original.packets,
                  "pre-admission missing outline changed original glyph packets");
            check(fallback.text==original.text && fallback.count==original.count,
                  "pre-admission refusal changed fade/layout");
        } else check(fallback.rejected && fallback.packets.empty(),
                     "admitted rejection replayed the original writer");
    }
    dialogue_budget=64;
    for(bool missing:{false,true}) {
        const auto original=draw(false,false,1,false);
        const auto fallback=draw(true,missing,1,false);
        if(missing)check(!fallback.rejected && fallback.packets==original.packets &&
                         fallback.text==original.text && fallback.count==original.count,
                         "budget resumption changed pre-admission refusal");
        else check(fallback.rejected && fallback.packets.empty(),
                   "budget resumption entered the retired writer");
    }
    dialogue_budget=5000000;
    // CR can also populate unmeasured row arrays. Keep that writer stock; its
    // resulting arrays and glyph packets must still match without a native try.
    const auto measuring=draw(false,false,1,true);
    const auto guarded=draw(true,false,1,true);
    check(guarded.text==measuring.text && guarded.packets==measuring.packets,
          "unmeasured dialogue replay repeated its row mutations");
    st8(0xa76fc0,0);refused_glyph=0;accept=true;
    native::install(submit,nullptr);ui::label_font=raster;
    const auto before=draws;
    draw_dialogue_tail(3,false);
    check(draws==before+1 && ld32(packet_context)==packets,
          "refused draw disabled the next native body or retained guest glyphs");
    native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
    std::cout<<"DIALOGUE_RECOVERY preadmission_packet_parity=PASS mandatory_refusal=PASS fade_once=PASS missing_font=PASS no_graphics_flush=PASS render_receipt=PASS budget_resume=PASS metric_writer=PASS next_draw=PASS\n";
}

// Full editable-story pipeline, sharing only the controlled mounted EVD/font
// boundaries with the existing fixture. The file parser, immutable publication,
// measured layout and retail draw bodies are the production owners.
Bytes edited_evd;
std::shared_ptr<const Bytes> edited_source(std::string_view name,std::size_t limit) {
    if(name!="Event/1.evd" || edited_evd.size()>limit)return {};
    return std::make_shared<const Bytes>(edited_evd);
}
void edited_dialogue_recovery(const Bytes &elf,const char *package,const char *edits,const char *source) {
    using namespace menu_draw_fixture;
    constexpr unsigned slot=0xc3fb98,text=slot+64,raw=0x200000,desc=0x180000,records=0x190000;
    constexpr unsigned stack=0x1800000,heap=0xe00000;
    edited_evd=read_file(source,1u<<20);
    NativeFontConfig font;font.proportional=true;
    std::string why;
    check(configure(package,elf,edited_source,Mode::observe_only,font,why,edits),why.c_str());
    check(config.targets.size()==1 && config.targets[0].replacement.size()>250 &&
          config.targets[0].virtual_ascii,"long Cyrillic file edit did not reach configured target");
    const auto &target=config.targets[0];
    check(target.replacement[0]==(russian_cp932(U'Ё')>>8) && target.replacement[1]==(russian_cp932(U'Ё')&255),
          "configured dialogue lost edited Cyrillic Yo");
    // The controlled font/heap boundary is unchanged: this Linux fixture does
    // not claim GDI rasterization or the game's allocator. Everything consuming
    // these metrics, source bytes and immutable pool executes production code.
    config.mode=Mode::present;config.guest_blob=heap;
    // The selected-face path rejects the *whole* bubble if a single quote
    // remains a full-width retail glyph. Exercise that path, not menu fallback.
    ui::set_dialogue_font(font);
    ui::dialogue_font_override=raster;
    for(auto &metric:config.metrics)metric={14,15};
    config.metrics[kRussianCount]={4,0};config.blank={4,0};
    std::copy(config.blob.begin(),config.blob.end(),g_ram+heap);
    Cpu c{};baseline(c);c.r[4].w[0]=1;c.r[5].w[0]=desc;c.r[6].w[0]=raw;
    check(!text_event(c,0x195d74),"event observer must retain parser ownership");
    const auto &event=config.events.at(1);
    std::copy(event.evd.begin(),event.evd.end(),g_ram+raw);
    const auto &record=event.records[0];
    st32(desc,1);st32(desc+4,records);st32(desc+8,raw+event.vm[0]);st32(desc+12,raw+event.vm[1]);
    st16(desc+0x330,0);
    st16(records,record.h[0]);st32(records+4,record.h[1]);st32(records+8,record.h[2]);
    st32(records+12,record.h[3]);st16(records+16,record.h[4]);st8(records+18,record.h[4]>>16);
    st32(records+20,raw+record.offset);
    c.r[29].w[0]-=304;c.r[18].w[0]=desc;c.r[16].w[0]=raw;
    check(!text_event(c,0x196014) && stats.source_matches==1,"edited dialogue source descriptor was not admitted");
    const auto publish=[&](unsigned columns,unsigned style=0) {
        std::fill_n(g_ram+slot,480,0);st16(slot,1);st16(slot+28,80);st8(slot+18,style);
        st32(text,slot+244);st8(text+4,16);st8(text+5,1);
        st8(text+16,128);st8(text+17,128);st8(text+18,128);st8(text+19,64);st16(text+20,4);
        st16(text+22,352);st16(text+24,352);st16(text+28,16);st8(text+30,columns);
        st16(text+174,100);st16(text+176,100);
        std::copy(target.original.begin(),target.original.end(),g_ram+slot+244);
        baseline(c);c.r[4].w[0]=records;
        check(!text_event(c,0x13f444),"edited selection replaced the source caller");
        c.r[29].w[0]-=144;c.r[17].w[0]=slot;c.r[16].w[0]=slot+244;c.r[30].w[0]=raw+target.offset;
        c.pc=0x13f2e8;
        bool measured=false;
        try { ps2::dispatch(c,0,0); }
        catch(const std::runtime_error &e) {
            measured=std::string_view(e.what())=="EXPECTED copied UI measure boundary 13f2f4";
            if(!measured)throw;
        }
        check(measured && ld16(text+48)>0,"retail pointer store/measure did not run");
    };
    publish(13);
    check(slots[0].metric && owns_dialogue_layout(slot,ld32(text)) && ld8(text+30)==255 &&
          ld16(text+48)>=6 && ld16(text+170)<=13*352,
          "file edit lost ownership, emergency word wrap or authored newline");
    const auto &layout=slots[0];
    check(layout.layout.size()>target.replacement.size(),"long edited word did not add measured CRs");
    ui::Target cached;cached.target=layout.layout;cached.ordinary=layout.offsets;
    const auto saved=Bytes(g_ram+text,g_ram+text+180);
    const auto pool=Bytes(g_ram+heap,g_ram+heap+config.blob.size()+kLayoutStride);
    const auto capture_path=std::getenv("AT1_DIALOGUE_CANVASES");
    std::vector<native::Canvas> captured_canvases;
    namespace side=::at1::dialogue_scene;
    static std::vector<side::Edge> edges;
    side::source_now.store(+[]()->std::uint64_t {return 17;});
    side::enqueue.store(+[](side::Edge edge,const side::Ticket &ticket) {
        check(ticket.source==17 && ticket.slot==slot,"edited dialogue sent the wrong source ticket");
        edges.push_back(edge);
        return true;
    });
    ::at1::camera::publish_x_scale(0.75f);
    struct Result { Bytes packets,object; unsigned count; bool rejected{}; };
    const auto draw=[&](bool candidate,bool refusal,int x,int y) {
        std::copy(saved.begin(),saved.end(),g_ram+text);
        prepare_cache(cached);rasterized.clear();
        native::install(candidate?submit:nullptr,nullptr);ui::label_font=raster;
        accept=!refusal;dialogue_origin_x=x;dialogue_origin_y=y;
        const auto before=draws;
        edges.clear();
        side::begin(slot,stack,packet_context,{{8,8,444,300},-150,8});
        const bool rejected=rejected_native_dialogue([&]{
            draw_dialogue_tail(unsigned(layout.offsets.size()),false);
        });
        check(rejected==refusal,"mandatory edited dialogue rejection mismatch");
        if(rejected) {
            check(draws==before+1 && ld32(packet_context)==packets &&
                  edges==std::vector<side::Edge>{side::Edge::begin},
                  "mandatory edited rejection replayed text or published a false finish");
            // Simulated termination: isolate the next independent fixture case.
            ui::state.scopes.clear();side::producer::open={};
            return Result{{},{g_ram+text,g_ram+text+180},ld32(packet_context+48),true};
        }
        // The native body owns completion even when all of its ink is clipped.
        const bool visible=x<640 && y<448;
        auto completion=side::Edge::cancel;
        if(candidate)completion=visible?side::Edge::finish:side::Edge::finish_empty_body;
        if(::at1::camera::active_x_scale()==::at1::camera::classic_x_scale)
            check(edges.empty(),"classic dialogue acquired a side scope");
        else
            check(edges==std::vector<side::Edge>{side::Edge::begin,completion},
                  "editable AOT body did not close/retire its exact side scope");
        if(candidate) {
            check(rasterized.find(U"«длинную кириллицу»")!=std::u32string::npos,
                  "edited quotes did not reach the selected proportional dialogue face");
            check(draws==before+visible && ld32(packet_context)==packets,
                  "clipped editable dialogue emitted a stock duplicate or lost its native receipt");
            if(visible)check(presented.x>=0 && presented.y>=0 &&
                            presented.x+int(presented.width)<=640 && presented.y+int(presented.height)<=448,
                            "edited glyph ink escaped the authored clipping rectangle");
        }
        return Result{{g_ram+packets,g_ram+ld32(packet_context)},
                      {g_ram+text,g_ram+text+180},ld32(packet_context+48)};
    };
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    const auto classic=draw(true,false,111,40);
    ::at1::camera::publish_x_scale(0.75f);
    check(draw(true,false,111,40).object==classic.object,
          "changing aspect ratio changed dialogue reveal or metrics");
    for(auto xy:{std::pair{111,40},std::pair{-12,-9},std::pair{620,430},std::pair{700,500}}) {
        const auto original=draw(false,false,xy.first,xy.second);
        const auto native_draw=draw(true,false,xy.first,xy.second);
        check(native_draw.object==original.object,"edited native draw changed typewriter/fade progression");
        // The fully clipped native row intentionally emits no canvas; its
        // source writer must not reappear at the original anchor.
        if(xy.first>=640)continue;
        if(capture_path)captured_canvases.push_back(presented);
        const auto fallback=draw(true,true,xy.first,xy.second);
        check(fallback.rejected && fallback.packets.empty(),
              "edited mandatory dialogue refusal entered the original writer");
    }
    if(capture_path) {
        // Retain the actual dense canvas coordinates and clipping. The Vulkan
        // consumer must project these onto the live scene, never normalize them.
        std::ofstream out(capture_path,std::ios::binary);
        const std::uint32_t count=std::uint32_t(captured_canvases.size());
        out.write("AT1DIA1\0",8);out.write(reinterpret_cast<const char *>(&count),4);
        for(const auto &canvas:captured_canvases) {
            check(!canvas.glyph_mode && native::valid(canvas),"dialogue capture requires a dense native canvas");
            const std::uint32_t header[]{unsigned(canvas.x),unsigned(canvas.y),canvas.width,canvas.height,canvas.raster_scale};
            out.write(reinterpret_cast<const char *>(header),sizeof header);
            out.write(reinterpret_cast<const char *>(canvas.rgba.data()),canvas.rgba.size()*4);
        }
        check(count==3 && bool(out),"cannot write original dialogue canvas captures");
    }
    check(pool==Bytes(g_ram+heap,g_ram+heap+pool.size()),"render/fallback mutated the edited immutable pool");
    // An owned common balloon must fit from its first fade sample. Otherwise
    // the completed frame and its text pop into view together at full opacity.
    constexpr unsigned frame=0x4177b0;
    constexpr int width=220,height=78,x=82;
    st32(frame+16,width);st32(frame+20,height);
    for(unsigned i=1;i<=8;++i)st16(frame+i*48+8,0xffff);
    for(const int y:{-16,59,385}) for(const unsigned phase:{1u,2u}) {
        const auto fitted_y=std::clamp(y,8,440-height);
        for(const unsigned opacity:{30u,66u,96u,100u}) {
            baseline(c);
            c.r[17].w[0]=slot+16;c.r[19].w[0]=stack+160;c.r[15].w[0]=0x58efe0;
            c.r[6].sd[0]=x;c.r[7].sd[0]=y;
            st32(stack+120,0x13e864);
            st32(stack+16,width);st32(stack+20,height);
            st32(stack+160,x+20);st32(stack+164,y+16);
            st16(slot+28,opacity);
            st8(slot+19,opacity==100?0:phase);
            check(!text_event(c,0x1401e0) && c.r[6].sw[0]==x && c.r[7].sw[0]==fitted_y &&
                  int(ld32(stack+160))==x+20 && int(ld32(stack+164))==fitted_y+16 &&
                  ld32(frame+16)==width && ld32(frame+20)==height,
                  "translated frame and text origin diverged during the stock fade");
        }
    }
    // A one-column common balloon can widen to avoid vertical overflow.
    // The fixed panel cannot. Only that refusal must keep the original
    // Japanese bytes and column policy for the real AOT measure.
    const auto before=stats.refusals;
    publish(1);
    check(slots[0].metric && owns_dialogue_layout(slot,ld32(text)) && ld8(text+30)==255 &&
          ld16(text+170)>352 && stats.refusals==before,"common balloon failed to widen");
    publish(1,1);
    check(!slots[0].metric && ld32(text)==slot+244 && ld8(text+30)==1 &&
          equal_guest(slot+244,target.original) && stats.refusals==before+1,
          "unfit edited layout did not retain the original source reply");
    ui::translated_dialogue_font.reset();
    ui::dialogue_font_override=nullptr;
    dialogue_origin_x=111;dialogue_origin_y=188;accept=true;
    native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
    std::cout<<"EDITED_DIALOGUE file_to_publication=PASS retail_measure_draw=PASS long_cyrillic_wrap=PASS clipping=PASS mandatory_refusal=PASS fade_once=PASS original_reply_on_layout_refusal=PASS\n";
}

#ifdef UI_TEST_DIALOGUE_RECOVERY
void native_choice_geometry() {
    // Bind one campaign-length row through the production EVD/UI bridge. Run
    // the actual strlen, maximum, selector init, row stores and anchor call.
    constexpr unsigned desc=0x1200000,menu=desc+21488,rows=desc+22568;
    constexpr unsigned source=0x1300000,translated=source+64;
    const Bytes original{0x83,0x41,0};
    const std::u32string_view caption=U"Мне ведь тоже никто, кроме Орики, не нужен.";
    Bytes target;
    for(const auto ch:caption) {
        const auto pair=translated_glyph_cp932(ch);
        target.push_back(std::uint8_t(pair>>8));target.push_back(std::uint8_t(pair));
    }
    target.push_back(0);
    ui::state={};ui::state.configured=true;ui::state.mode=Mode::present;
    ui::state.proportional=true;ui::state.font=config.font;ui::index_original_font();
    for(int i=0;i<kGlyphCount;++i)ui::state.glyphs.push_back(glyph_scalar(i));
    seed_ui_fixture_metrics({5,0});
    std::copy(original.begin(),original.end(),g_ram+source);
    std::copy(original.begin(),original.end(),g_ram+source+16);
    std::copy(target.begin(),target.end(),g_ram+translated);
    std::fill_n(g_ram+desc,23248,0);
    st16(desc+0x330,1);st32(desc+16,source);st32(desc+20,translated);
    const auto run=[&](unsigned width) {
        Cpu c;baseline(c);c.r[4].w[0]=desc;call_native(c,0x18bdd0);
        check(ld32(menu+4)==630-width && ld32(menu+8)==240 && ld32(menu+12)==2 &&
              ld32(rows+4)==source && ld32(rows+36)==translated &&
              ld16(desc+23208)==0 && ld16(desc+23210)==1,"EVD choice anchor, count or order changed");
        for(unsigned row:{rows,rows+32})for(unsigned off:{12u,20u,28u})
            check(ld32(row+off)==width,"EVD choice frame widths diverged");
    };
    const auto stock=75u+20u*unsigned(caption.size());
    run(stock); // Same bytes without a live binding must retain the retail width.
    std::string why;
    check(ui::bind_external(1,source+16,original,translated,target,why),why.c_str());
    const unsigned spaces=std::count(caption.begin(),caption.end(),U' ');
    const unsigned ink=18*16+(caption.size()-1-spaces)*120+spaces*60;
    const auto fitted=75+20*((ink+319)/320);
    check(stock>630 && fitted<=620,"choice does not exercise the off-screen case");
    run(fitted);
    ui::state.mode=Mode::observe_only;run(stock);ui::state.mode=Mode::present;
    ui::unbind_external(1);run(stock);
    std::cout<<"EVD_CHOICE offscreen_fit=PASS aligned_rows=PASS original_order=PASS revoked_binding=PASS\n";
}
#endif

int main(int argc,char **argv) {try {
#ifdef UI_TEST_DIALOGUE_ADMISSION
    native_dialogue_font_admission();
#else
#if defined(UI_TEST_DIALOGUE_RECOVERY)
    check(argc==5,"ELF PACKAGE EDITS EVD");
#elif defined(UI_TEST_NEMO_LABELS)
    check(argc==4,"ELF PACKAGE_OR_DASH TARGET_HEX");
#else
    check(argc==3,"ELF PACKAGE");
#endif
    const auto elf = fixture::load_retail_ram(argv[1]);
    at1_text::NativeFontConfig font;std::string why;
#if defined(UI_TEST_DIALOGUE_RECOVERY)
    native_dialogue_transitions();
    native_dialogue_recovery();
    edited_dialogue_recovery(elf,argv[2],argv[3],argv[4]);
    native_choice_geometry();
#elif defined(UI_TEST_CAPACITY)
    // Supply the already configured shared story heap and controlled metrics.
    // Real UI configure reserves its immutable bytes; only heap address and
    // font device are controlled, as in the existing no-window CPU fixtures.
    config.mode=Mode::present;config.blob.resize(32);config.targets.emplace_back();attempted=true;
    if(!ui::configure(argv[2],elf,Mode::present,font,why))throw std::runtime_error(why);
    const auto wire=at1_text::read_file(argv[2],32u<<20);
    const auto rows=at1_text::word(wire,40);
    check(rows>4096 && ui::state.targets.size()==rows,"native admission requires real >4096 rows");
    const auto reserved=config.blob.size();
    check(reserved==32+ui::guest_blob().size()+16 && config.external_ranges.size()==1,
          "shared reservation includes the aligned UI and trailing guard");
    if(!at1_name_text::configure(argv[2],elf,Mode::present,font,why,true))throw std::runtime_error(why);
    check(at1_name_text::state_requires_cold_boot() && config.blob.size()==reserved &&
          config.external_ranges.size()==1,"campaign names must not reserve a second guest range");
    // With the full UI present, exercise the last legal append and first
    // illegal byte, accounting for both the guard and five layout slots.
    const auto room=(4u<<20)-reserved-5*kLayoutStride;
    check(room>=32,"capacity fixture needs space for a guarded append");
    Bytes extra(room-15,0);
    std::uint32_t offset=1;
    check(!reserve_external_text_blob(extra,offset,why) && !offset &&
          why=="shared immutable text pool capacity exceeded" && config.blob.size()==reserved &&
          config.external_ranges.size()==1,"oversized append mutated the shared pool");
    extra.pop_back();
    if(!reserve_external_text_blob(extra,offset,why))throw std::runtime_error(why);
    check(offset==reserved && config.blob.size()+5*kLayoutStride==(4u<<20),"exact shared pool fit");
    ui::state.proportional=true;
    seed_ui_fixture_metrics({10,10});

    constexpr unsigned heap=0xe00000, original_proxy=0x1900000, target_proxy=0x1a00000, stride=16, slots=4096;
    const Bytes stock{0x83,0x41,0};
    const auto pair=translated_glyph_cp932(U'Ж');
    const Bytes translated{std::uint8_t(pair>>8),std::uint8_t(pair),0};
    auto bind=[&](unsigned i,std::uint64_t generation) {
        const auto source=original_proxy+i*stride,target=target_proxy+i*stride;
        std::copy(stock.begin(),stock.end(),g_ram+source);
        std::copy(translated.begin(),translated.end(),g_ram+target);
        return ui::bind_external(generation,source,stock,target,translated,why);
    };
    check(bind(0,1),why.c_str()); // An external generation can predate publication.
    const auto blob=ui::guest_blob();std::copy(blob.begin(),blob.end(),g_ram+heap);
    check(ui::publish(heap,why),why.c_str());
    check(ui::state.targets[rows].pointer==target_proxy,"static publication must not overwrite the live external pointer");
    // A translated choice is not a new source, even if the caller can
    // present exactly the bytes at that address. Refuse before publishing.
    const auto fresh_source=original_proxy+stride,fresh_pointer=target_proxy+stride;
    std::copy(stock.begin(),stock.end(),g_ram+fresh_source);
    std::copy(translated.begin(),translated.end(),g_ram+fresh_pointer);
    auto refuse=[&](auto source,auto original,auto pointer,auto target) {
        check(!ui::bind_external(2,source,original,pointer,target,why) &&
              why=="duplicate UI external alias" && ui::state.targets.size()==rows+1 &&
              ui::find_source(original_proxy)==rows && ui::find_source(fresh_source)==rows+1,
              "overlapping choice sources/pointers must not acquire either identity");
    };
    refuse(target_proxy,translated,fresh_pointer,translated);
    refuse(fresh_source,stock,original_proxy,stock);
    refuse(fresh_source,stock,fresh_source+1,std::span(stock).subspan(1));
    refuse(fresh_source,stock,target_proxy+2,std::span(translated).subspan(2));
    refuse(heap,blob.first(1),fresh_pointer,translated);
    const auto &pinned=ui::state.targets.front();
    refuse(fresh_source,stock,pinned.source,pinned.original);
    for(unsigned i=1;i<slots;++i)if(!bind(i,i+1))throw std::runtime_error(why);
    check(!bind(slots,slots+1) && why=="UI external generation/binding capacity","independent external slot limit+1 must fail");
    check(ui::state.targets.size()==rows+slots,"independent 4096 live external slots");

    unsigned first=rows,last=rows,late_row=rows;
    std::size_t cursor=44,published=0;
    for(unsigned i=0;i<rows;++i) {
        const auto file=at1_text::word(wire,cursor), ns=at1_text::word(wire,cursor+4);
        const auto nt=at1_text::word(wire,cursor+8), flags=at1_text::word(wire,cursor+12);cursor+=16;
        const auto original=std::span(wire).subspan(cursor,ns),target=std::span(wire).subspan(cursor+ns,nt);cursor+=ns+nt;
        const auto &t=ui::state.targets[i];
        Bytes expected(target.begin(),target.end());
        // Interpret the wire-only join hint at glyph boundaries.
        for(std::size_t j=0;j+1<expected.size();j+=expected[j]>=128?2:1)
            if(expected[j]==0xf0 && expected[j+1]==0xa2)expected[j+1]=0x40;
        if(at1_text::save_console_wordmark_source(ui::address(file,ns))) {
            const auto wordmark=at1_text::save_console_wordmark;
            const auto at=std::search(expected.begin(),expected.end(),wordmark.begin(),wordmark.end());
            check(at!=expected.end(),"source-bound save status lacks its protected wire wordmark");
            expected.erase(at,at+wordmark.size());
        }
        check(t.source==ui::address(file,ns) && t.format==flags && ui::equal(t.source,original) &&
              t.target==expected && ui::find_source(t.source)==i,"wire row, actual ELF source, authored bytes and stable row index");
        if(flags){check(!t.pointer,"format may not enter direct pointer index");continue;}
        check(t.pointer==heap+published && ui::equal(t.pointer,expected),"exact immutable published offset/readback");
        published=(published+expected.size()+31)&~std::size_t(15);
        if(!std::ranges::any_of(t.ordinary,[&](auto at){return ps2::at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256u+t.target[at+1]))!=0;}))continue;
        if(first==rows || t.source<ui::state.targets[first].source)first=i;
        if(last==rows || t.source>ui::state.targets[last].source)last=i;
        late_row=i;
    }
    check(cursor==wire.size() && published==blob.size() && first!=last && last<rows && late_row>=4096 && late_row<rows,
          "wire EOF and early/late source and package rows covered");

    const auto acquire=[&](unsigned source) {
        Cpu c{};baseline(c);c.r[4].w[0]=object_address;
        std::fill_n(g_ram+object_address,180,0);
        st32(object_address,source);st16(object_address+22,352);st8(object_address+30,100);
        check(ui::wants_buffer(c,0x132af0) && !ui::observe(c,0x132af0),"direct source must enter original measure");
        return c;
    };
    const auto release=[&](Cpu &c,unsigned source) {
        c.r[16].w[0]=object_address;c.r[29].w[0]-=2176;
        check(!ui::observe(c,0x132e34) && ui::state.scopes.empty() && ld32(object_address)==source,"scope restores original pointer");
    };
    for(auto row:{first,last,late_row,rows+slots-1}) {
        const auto &t=ui::state.targets[row];auto c=acquire(t.source);
        check(ld32(object_address)==t.pointer && ui::state.scopes.back().target==row,"exact published address and lease index");
        const auto at=*std::ranges::find_if(t.ordinary,[&](auto o){return ps2::at1_text::translated_glyph_scalar(std::uint16_t(t.target[o]*256u+t.target[o+1]))!=0;});
        auto m=c;m.r[16].w[0]=object_address;m.r[15].w[0]=352;
        const auto sp=m.r[29].w[0];st16(sp+60,100);st32(sp+36,t.pointer+at);
        const auto advances=ui::counters().metric_advances;
        st32(object_address,t.pointer+1);
        ui::metric(m,0x132cd8);
        check(m.r[15].w[0]==352 && ui::counters().metric_advances==advances,"interior pointer must not obtain metrics");
        st32(object_address,t.pointer);
        ui::metric(m,0x132cd8);
        check(m.r[15].w[0]==352*100*10/2400 && ui::counters().metric_advances==advances+1,"exact indexed glyph advance");
        if(t.external) {
            bool refused=false;
            try {ui::unbind_external(slots);} catch(const std::runtime_error &e){refused=std::string_view(e.what()).starts_with("revoke active UI choice scope");}
            check(refused,"cannot revoke an active external scope");
        }
        release(c,t.source);
    }
    const auto source=ui::state.targets[last].source;const auto original_byte=ld8(source);
    st8(source,original_byte^1);check(ui::direct_layout_target(source).empty(),"indexed source must retain exact source-byte guard");st8(source,original_byte);
    const auto retired=original_proxy+(slots-1)*stride;
    ui::unbind_external(slots);
    check(ui::find_source(retired)==ui::state.targets.size() && bind(slots,slots+1),"external retirement frees independent slot for reuse");
    check(ui::find_source(original_proxy+slots*stride)==rows+slots-1 && ui::state.targets.size()==rows+slots,
          "reuse must retain the slot index without appending");
    auto c=acquire(original_proxy+slots*stride);release(c,original_proxy+slots*stride);
    ui::unbind_external(2);ui::unbind_external(3);
    const auto reused_source=original_proxy+stride;
    config.guest_blob=target_proxy+stride;
    config.targets[0].original=stock;config.targets[0].replacement=translated;
    EventSource choices;choices.choice_targets={0,0};
    Active event{};event.raw=reused_source;event.generation=slots+2;
    bool refused=false;
    try {bind_choices(event,choices);} catch(const std::runtime_error &e) {
        refused=std::string_view(e.what())=="duplicate UI external alias";
    }
    check(refused && ui::find_source(reused_source)==ui::state.targets.size(),
          "a refusal must roll back earlier choices before publishing any pointers");
    check(bind(1,event.generation) && bind(2,event.generation),"rebind a whole choice generation");
    ui::unbind_external(event.generation);
    check(ui::find_source(reused_source)==ui::state.targets.size() &&
          ui::find_source(reused_source+stride)==ui::state.targets.size() &&
          ui::find_source(original_proxy)==rows,"revoke only the selected generation");
    ui::retire_replaced_heap();
    check(ui::state.targets.size()==rows && bind(0,1) && ui::find_source(original_proxy)==rows,
          "restored heap retained old choices or slot indices");
    std::copy(blob.begin(),blob.end(),g_ram+original_proxy);
    check(!ui::publish(original_proxy,why),"published over a live choice");
    std::cout<<"UI_CAPACITY static="<<rows<<" published_bytes="<<published<<" external="<<slots
             <<" exact_readback=PASS early_late_metrics=PASS source_drift=PASS revoke_reuse=PASS\n";
#elif defined(UI_TEST_NEMO_LABELS)
    const bool enabled=std::string_view(argv[2])!="-";
    const auto path=enabled?std::filesystem::path(argv[2]):std::filesystem::path{};
    check(ui::configure(path,elf,at1_text::Mode::observe_only,font,why),why.c_str());
    const Bytes original{0x8b,0xf3,0x8d,0x60,0x93,0x73,0x8e,0x73,0x83,0x6c,0x83,0x82,0};
    const std::string_view hex=argv[3];Bytes target;
    check(hex.size()%2==0,"invalid expected hex");
    for(std::size_t i=0;i<hex.size();i+=2)
        target.push_back(static_cast<std::uint8_t>(std::stoul(std::string(hex.substr(i,2)),nullptr,16)));
    if(enabled){
        check(ui::state.targets.size()==264 && ui::stats.deferred_templates==1,"UI package admission");
        // Controlled shared heap, as in the AOT fixture below. This probe
        // executes the real entry/exit adapter, not the renderer or allocator.
        ui::state.mode=at1_text::Mode::present;
        const auto blob=ui::guest_blob();std::copy(blob.begin(),blob.end(),g_ram+0xe00000);
        check(ui::publish(0xe00000,why),why.c_str());
    }
    for(unsigned address:{0x00a1bdb8u,0x00a395f0u}) {
        Cpu c{};baseline(c);c.r[4].w[0]=object_address;
        st32(object_address,address);st16(object_address+22,352);st8(object_address+30,100);
        const auto before=c;
        check(equal_guest(address,original),"Nemo original retail name drift");
        check(!ui::observe(c,0x132af0),"must continue to original measure");
        check(!std::memcmp(&before,&c,sizeof c),"measure entry altered CPU");
        const auto selected=ld32(object_address);
        check(enabled ? selected!=address && equal_guest(selected,target) : selected==address,
              "incorrect Nemo UI source selection");
        if(enabled){
            c.r[16].w[0]=object_address;c.r[29].w[0]-=2176;
            check(!ui::observe(c,0x132e34) && ui::state.scopes.empty(),"Nemo UI scope did not close");
        }
        check(ld32(object_address)==address && equal_guest(address,original),"Nemo source not preserved");
    }
    std::cout<<"PASS Nemo native entry and original fallback\n";
#else
    if(!ui::configure(argv[2],elf,at1_text::Mode::observe_only,font,why))throw std::runtime_error(why);
    check(ui::state.targets.size()==264 && ui::stats.deferred_templates==1,"native 264 row admission");
    check(std::find(ui::state.glyphs.begin(),ui::state.glyphs.end(),U'…')!=ui::state.glyphs.end(),"choice punctuation absent from no-ellipsis UI prewarm domain");
    Cpu c{};fresh(c,ui::state.targets[0].source);auto before=c;
    auto pointer=ld32(object_address);check(!ui::observe(c,0x132af0),"UI observe must fall through");
    check(!std::memcmp(&before,&c,sizeof c)&&ld32(object_address)==pointer,"observe-only mutation");
    // Manual publication is a controlled heap boundary, not an allocator proof.
    ui::state.mode=at1_text::Mode::present;ui::state.proportional=true;
    seed_ui_fixture_metrics({5,0});
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
    // Copied popups can allocate the shared core pool before any direct UI
    // publication. An intervening EVD-choice binding must retain its own target
    // when the first later menu publishes UI's immutable subspan.
    const auto cold_original=ui::state.targets[0].original,cold_target=ui::state.targets[0].target;
    std::copy(cold_original.begin(),cold_original.end(),g_ram+0x1750000);
    std::copy(cold_target.begin(),cold_target.end(),g_ram+0x1770000);
    check(ui::bind_external(1005,0x1750000,cold_original,0x1770000,cold_target,why),why.c_str());
    check(!ui::publish(0xe00001,why),"unaligned publication");
    check(ui::publish(0xe00000,why),why.c_str());
    check(ui::state.targets.back().pointer==0x1770000,"late UI publication stole an external generation's target");
    ui::unbind_external(1005);ui::state.targets.pop_back();ui::state.external_slots.clear(); // isolate later row census
    Bytes originals;for(auto &t:ui::state.targets)originals.insert(originals.end(),t.original.begin(),t.original.end());
    unsigned measured=0,drawn=0,draw_packets=0;
    for(auto &t:ui::state.targets) {
        if(t.format)continue;
        fresh(c,t.source);c.r[4].w[0]=object_address;auto measure_before=ui::stats.measurements;auto metric_before=ui::stats.metric_advances;
        call_native(c,0x132af0);
        check(ui::stats.measurements==measure_before+1,"target silently fell back to Japanese measure");
        auto owned=std::count_if(t.ordinary.begin(),t.ordinary.end(),[&](auto at){return ps2::at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))!=0;});
        check(ui::stats.metric_advances==metric_before+owned,"native measurement did not consume every translated ordinary glyph");
        check(ld32(object_address)==t.source && ui::state.scopes.empty(),"measure source pointer/scope restoration");
        check(ld16(object_address+48)>0,"native measure did not fill line geometry");++measured;
        // Exercise every ordinary-only supplied string through full native draw
        // cache-hit and packet-emission path; controls receive separate witnesses.
        if(t.controls.empty()) {
            prepare_cache(t);c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
            auto draw_before=ui::stats.draws;auto advances_before=ui::stats.metric_advances;
            call_native(c,0x13233c);
            check(ui::stats.draws==draw_before+1 && ui::stats.metric_advances==advances_before+owned,"target silently fell back to Japanese draw/advances");
            check(ld32(object_address)==t.source && ui::state.scopes.empty(),"draw source pointer/scope restoration");
            check(ld32(packet_context)>packets,"native draw produced no packet bytes");
            ++drawn;draw_packets+=ld32(packet_context)-packets;
        }
    }
    // Exact native name selector returns original table pointer, not guessed
    // content or host translation; UI then consumes that original pointer.
    for(unsigned i=0;i<8;++i) {
        baseline(c);c.r[4].w[0]=i;call_native(c,0x185120);
        check(c.r[2].w[0]==ld32(0x6f2028+4*i),"native name lookup changed");
        fresh(c,c.r[2].w[0]);c.r[4].w[0]=object_address;call_native(c,0x132af0);
    }
    // Original 14-row main-menu producer writes native item IDs and source
    // pointer, then stops at the explicit bounded-slice continuation trap.
    constexpr unsigned menu=0x1600000;
    st32(menu+1116,14);st32(menu+16,1);
    for(unsigned i=0;i<14;++i)st16(menu+1080+i*2,i+4);
    baseline(c);c.r[17].w[0]=menu;c.pc=0x2bf1b4;c.budget=5000000;
    bool boundary=false;try{ps2::dispatch(c,0,0);}catch(const std::runtime_error &e){boundary=std::string(e.what())=="EXPECTED menu producer boundary 2bf218";}
    check(boundary,"unexpected menu producer boundary");
    for(unsigned i=0;i<14;++i) {
        check(ld16(menu+1120+i*8)==3&&ld16(menu+1122+i*8)==3,"menu type/selection fields changed");
        check(ld32(menu+1124+i*8)==ld32(0x890b40+i*8),"menu native source pointer changed");
    }
    constexpr unsigned widgets=0x1780000;
    std::copy(g_ram+0x417c30,g_ram+0x417c30+4*48,g_ram+widgets);
    check(ld16(widgets+3*48+12)==15,"actual menu template is not the proven bitmap-text type15");
    for(unsigned i=0;i<14;++i) {
        auto item=menu+1120+i*8;auto source=ld32(item+4);
        baseline(c);c.r[4].w[0]=widgets;c.r[5].w[0]=item;call_native(c,0x11e0ec);
        check(ld32(widgets+3*48+24)==source,"native item3 setter did not select widget string");
        baseline(c);c.r[4].w[0]=widgets+3*48;c.r[5].w[0]=object_address;call_native(c,0x116510);
        check(ld32(object_address)==source,"native widget-to-text constructor lost pointer provenance");
        auto index=ui::find_source(source);check(index<ui::state.targets.size(),"actual main-menu label absent from source lookup");
        auto &t=ui::state.targets[index];prepare_cache(t);auto draws_before=ui::stats.draws;
        c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;call_native(c,0x13233c);
        check(ui::stats.draws==draws_before+1,"actual menu widget fell back to Japanese");
        check(ld32(object_address)==source && ld32(packet_context)>packets,"native menu widget produced no original draw packets");
        check(ld32(item+4)==source && ld16(item)==3 && ld16(item+2)==3,"UI changed source menu item/selection semantics");
    }
    {
        using namespace menu_draw_fixture;
        native::install(submit,nullptr);
        ui::label_font=raster;
        const auto run = [&](unsigned source,int field_row,bool russian,bool queued,unsigned legacy_cell=0) {
            const bool field=field_row>=0;
            ui::state.mode=russian?at1_text::Mode::present:at1_text::Mode::observe_only;
            const auto w=widgets+3*48;
            if (field) {
                // The real main producer sets the widget source; not a test
                // entry with an arbitrary string or fabricated TextObject.
                std::copy_n(g_ram+0x417cc0,48,g_ram+w);
                baseline(c);c.r[4].w[0]=widgets;c.r[5].w[0]=menu+1120+field_row*8;
                call_native(c,0x11e0ec);
            } else {
                constexpr unsigned stock=0x42cb70;
                const auto offset=(source==0xa369d0 || source==0xa369e0)?168:504;
                std::copy_n(g_ram+stock+offset-24,48,g_ram+w);
                st32(w+24,source); // controlled live System choice; actual type-16 consumer below
            }
            check(ld32(w+24)==source,"native label widget source");
            const auto saved_cell=ld32(w+20);
            if (legacy_cell) st32(w+20,legacy_cell);
            if(!accept) prepare_cache(ui::state.targets[ui::find_source(source)]);
            baseline(c);
            const auto sp=c.r[29].w[0], o=sp+(field?464:656);
            const auto ret=sp+2224+48+16;
            auto before_draw=draws;auto before_flush=flushes;rasterized.clear();
            st64(sp+2216,0x1163f4);st64(sp+2224+32,0x11907c);
            st64(ret-16,field?0x2bedf4:0x11e4e8);st64(ret+16,0x11e430);st64(ret+48,0x2cda90);
            st32(0xc265dc,96);
            st32(packet_context,packets);st32(packet_context+48,queued?4:0);
            c.r[21].w[0]=w;c.r[23].w[0]=packet_context;
            c.r[22].w[0]=(1728+180)*16-std::int16_t(ld16(w+4))*16;
            c.r[30].w[0]=(1824+52)*16-std::int16_t(ld16(w+6))*16;
            c.pc=field?0x117164:0x11724c;
            // The original type-15/16 call and host painter must work with no
            // guest FontList, bank pointer or cache provider available.
            const auto list=ld32(0x58de80),bank=ld32(0x58dea8);
            st32(0x58de80,0);st32(0x58dea8,0);
            const bool rejected=!accept && rejected_native_label([&]{ps2::dispatch(c,0,0);},
                                                                 "owned native menu draw refused");
            if(accept)ps2::dispatch(c,0,0);
            st32(0x58de80,list);st32(0x58dea8,bank);
            st32(w+20,saved_cell);
            check(draws==before_draw+1 && flushes==before_flush,"native label did not submit exactly once without a guest flush");
            check(ld32(packet_context)==packets && ld32(packet_context+48)==unsigned(queued)*4 &&
                  ld32(o)==source && ld32(w+24)==source,
                  "native label produced guest glyph packets or rewrote queued chrome/source");
            if(!accept) {
                check(rejected && c.r[29].w[0]==sp,"refused owned label resumed the guest writer");
                return;
            }
            check(c.pc==0x1163f4 && c.r[29].w[0]==sp+2224,"native type-15/16 did not unwind");
            check(presented.y==54 && presented.height==(field?12u:11u) && presented.raster_scale==4,
                  "role baseline, cell, or painter detail changed");
            check(field?presented.x==180:std::abs((2*presented.x+int(presented.width))-360)<=1,
                  "native left/centre alignment lost");
            check(std::any_of(presented.rgba.begin(),presented.rgba.end(),[&](auto p){return (p>>24)==96 &&
                  (p&0xffffff)==(field?0u:0xffffffu);}),"retail ink or fade lost");
            check(!rasterized.empty() && (russian || rasterized.front()>=0x3000),"JP/RU label did not reach the native font");
            if(!field) {
                const auto text=ui::system_value(source);
                check(bool(text),"native System page could not capture its type-16 value");
                native::Canvas canvas;
                const auto *value=ui::prepare_setting_value(*text,180*16,52*16,96,canvas);
                check(value,"native System page value was refused");
                const auto pixels=ink_reference::raster(canvas);
                check(pixels.x==presented.x && pixels.y==presented.y &&
                      pixels.width==presented.width && pixels.height==presented.height &&
                      pixels.rgba==presented.rgba,
                      "native System page differs from the actual type-16 value painter");
            }

        };
        std::array<native::Canvas,14> jp_rows,ru_rows;
        for (unsigned i=0;i<14;++i) {
            const auto source=ld32(0x890b40+i*8);
            run(source,i,false,false);
            auto japanese=rasterized;
            jp_rows[i]=presented;
            run(source,i,true,false);
            ru_rows[i]=presented;
            check(japanese!=rasterized,"approved Russian label not selected");
            check(jp_rows[i].visual_owner && jp_rows[i].visual_owner==ru_rows[i].visual_owner,
                  "field-menu owner changed with localization");
            for(unsigned previous=0;previous<i;++previous)
                check(ru_rows[previous].visual_owner!=ru_rows[i].visual_owner,
                      "reused field-menu widget conflated two authored action rows");
        }
        // Missing and reordered rows must not migrate old visibility events
        // to the next label in this reused widget, independent of language.
        const auto previous_scale=at1::camera::active_x_scale();
        for(const auto scale:{at1::camera::classic_x_scale,at1::camera::wide_x_scale})
        for(bool russian:{false,true})for(unsigned i:{12u,0u,13u,12u,4u,13u}) {
            at1::camera::publish_x_scale(scale);
            run(ld32(0x890b40+i*8),i,russian,false);
            const auto &prior=russian?ru_rows[i]:jp_rows[i];
            check(presented.visual_owner==prior.visual_owner && presented.x==prior.x &&
                  presented.y==prior.y && presented.width==prior.width &&
                  presented.height==prior.height && presented.rgba==prior.rgba,
                  "reordered field-menu row lost stable owner/ink geometry");
        }
        at1::camera::publish_x_scale(previous_scale);
        std::cout<<"FIELD_MENU_VISUAL_IDENTITY rows=14 JP_RU=PASS aspect_4_3_16_9=PASS reordering_and_repeat=PASS source_pixels_equal=PASS\n";
        for (unsigned source : {0xa369d0u,0xa369e0u,0xa79578u,0xa79580u}) {
            yield_flush=true;run(source,-1,false,true);
            auto japanese=rasterized;
            yield_flush=false;run(source,-1,true,true);
            check(japanese!=rasterized,"approved Russian System value not selected");
        }
        // Install a grammar-checked mixed target at the same authenticated
        // source. The decoder and painter see JP, native Cyrillic and Latin.
        const auto source=ld32(0x890b40);
        auto &entry=ui::state.targets[ui::find_source(source)];
        auto saved=entry;
        entry.target={0x83,0x41}; // ア
        for (char32_t ch : std::u32string_view(U"Ж A")) {
            const auto pair=translated_glyph_cp932(ch);
            entry.target.push_back(pair>>8);entry.target.push_back(pair&255);
        }
        entry.target.push_back(0);ui::parse(entry,true);
        run(source,0,true,false);
        check(rasterized==U"アЖ A","mixed authenticated source was not decoded in order");
        auto mixed=presented;
        run(source,0,true,false,32);
        check(mixed.x==presented.x && mixed.y==presented.y && mixed.width==presented.width &&
              mixed.height==presented.height && mixed.rgba==presented.rgba,"legacy cell size leaked into native layout");
        entry=std::move(saved);
        accept=false;
        yield_flush=true;
        run(0xa79578,-1,true,true); // queued chrome cannot reopen the retired glyph writer
        yield_flush=false;
        run(source,0,true,false); // refusal is fatal with an empty guest queue too
        std::cout<<"ROLE_LABELS main=14 system=4 JP_RU_mixed=PASS stock_bank_disabled=PASS role_layout=PASS mandatory_refusal=PASS no_graphics_flush=PASS\n";
        enum class CardOwner { items, field, foreign };
        const auto actor_card = [&](CardOwner owner,unsigned actor,bool russian,bool dim,bool queued,bool admitted,
                                   bool wrong_field_grid=false) {
            const bool field=owner==CardOwner::field, foreign=owner==CardOwner::foreign || wrong_field_grid;
            ui::state.mode=russian?at1_text::Mode::present:at1_text::Mode::observe_only;
            accept=admitted;yield_flush=queued;
            baseline(c);const auto sp=c.r[29].w[0];
            const auto ctx=field?field_context:packet_context;
            const auto field_object=sp+2528;
            const auto grid=field?field_object+1584u+16u*unsigned(wrong_field_grid):0x1900000u;
            const auto card=grid+16+(field?0:5360),w=card+308;
            const auto source=ld32(0x6f2028+actor*4);
            std::copy_n(g_ram+0x418230,14*48,g_ram+card+212);
            st8(card+13,1);st16(card+104,0);st16(card+112,actor);st64(card+200,dim?1:0);
            const auto x=field?240u:200u,y=field?20u:80u;
            st32(card+52,(1728+x)*16);st32(card+56,(1824+y)*16);
            baseline(c);c.r[17].w[0]=card;c.r[2].w[0]=actor;c.pc=0x2c06fc;
            ps2::dispatch(c,0,0);
            check(c.pc==0x2c039c && ld32(w+24)==source,"card producer did not publish the selected actor name");
            check(ld8(w+28)==(dim?64:128),"card producer lost original name tint");

            if(russian && (field || foreign || !admitted)) prepare_cache(ui::state.targets[ui::find_source(source)]);
            baseline(c);
            if(field) {
                // Run the original field call and grid prologue up to the
                // card call. The test controls the non-text/lower stack frames.
                st16(grid+42896,1);
                c.r[29].d[0]=field_object;c.r[17].d[0]=ctx;
                c.r[18].d[0]=grid-1584;c.pc=0x2bf688;
                ps2::dispatch(c,0,kMaxDepth);
                check(c.pc==0x2c189c && c.r[5].w[0]==grid,"field producer did not pass the card grid");
                ps2::dispatch(c,0,kMaxDepth);
                check(c.pc==0x2c0624 && c.r[5].w[0]==card && c.r[29].w[0]==sp+2480,
                      "original grid did not select the field card");
                c.r[29].d[0]=sp;
            } else {
                st64(sp+2520,0x2c22d4);st64(sp+2544,foreign?0x2c29f8:0x327d34);
            }
            st64(sp+2216,0x1163f4);st64(sp+2232,card);st64(sp+2256,0x2c09b8);st64(sp+2408,grid);
            st64(sp+2464,0x2c18f4);
            std::fill_n(g_ram+ctx,104,0);
            st32(0xc265dc,96);st32(ctx,packets);st32(ctx+48,queued?4:0);
            c.r[21].w[0]=w;c.r[22].w[0]=ld32(card+52);c.r[30].w[0]=ld32(card+56);c.r[23].w[0]=ctx;
            rasterized.clear();const auto before_draw=draws,before_flush=flushes;
            const auto list=ld32(0x58de80),bank=ld32(0x58dea8);
            if (!foreign && admitted && (!field || !russian)) { st32(0x58de80,0);st32(0x58dea8,0); }
            c.pc=0x117164; // real type-15 object and draw call
            const bool rejected=!foreign && !admitted && rejected_native_label([&]{ps2::dispatch(c,0,0);},
                                                                                "owned native actor label draw refused");
            if(foreign || admitted)ps2::dispatch(c,0,0);
            st32(0x58de80,list);st32(0x58dea8,bank);
            check(ld32(w+24)==source,"Items widget source");
            check(draws==before_draw+unsigned(!foreign) && flushes==before_flush,
                  field?"field actor native submission/flush count":"Items native submission/flush count");
            if(!foreign)check(ld32(ctx)==packets && ld32(ctx+48)==unsigned(queued)*4,
                              "owned actor label wrote guest glyphs or changed queued chrome");
            if(!foreign && !admitted) {
                check(rejected && c.r[29].w[0]==sp,"refused owned actor label resumed the guest writer");
                return;
            }
            check(c.pc==0x1163f4 && c.r[29].w[0]==sp+2224,"Items widget unwind");
            if(!foreign && admitted) {
                check(presented.x==int(x+17) && presented.y==int(y+11) && presented.height==12 && presented.raster_scale==4,
                      "actor name role geometry differs across card owners");
                check(std::any_of(presented.rgba.begin(),presented.rgba.end(),[&](auto p){return (p>>24)>0 && (p>>24)<=96 &&
                      (p&0xffffff)==(dim?0x808080:0xffffff);}),"Items name lost stock tint or opacity");
                check(!rasterized.empty() && (russian?rasterized.front()<0x3000:rasterized.front()>=0x3000),
                      "Items name used wrong locale glyphs");
            } else {
                check(ld32(ctx)>packets,"foreign card did not retain original glyph draw");
            }
        };
        for(unsigned i=0;i<8;++i) for(bool russian:{false,true}) actor_card(CardOwner::items,i,russian,i%2,i%2,true);
        actor_card(CardOwner::items,0,true,false,true,false); // mandatory submission refusal with queued chrome
        actor_card(CardOwner::foreign,0,true,false,false,false); // another menu with identical text/geometry
        std::cout<<"ITEM_NAMES actors=8 JP_RU=PASS dim_and_fade=PASS no_guest_packets=PASS mandatory_refusal=PASS no_graphics_flush=PASS other_owner=PASS\n";
        for(unsigned i=0;i<8;++i) for(bool russian:{true,false}) actor_card(CardOwner::field,i,russian,i%2,i%2,true);
        actor_card(CardOwner::field,0,true,false,true,false);
        actor_card(CardOwner::field,0,true,false,false,false,true);
        std::cout<<"FIELD_CARD_NAMES actors=8 JP_RU=PASS actor_role=PASS dim_and_fade=PASS no_guest_packets=PASS wrong_grid=PASS\n";
        {
            // Real mode table + list factory + row command interpreter. The
            // fixture controls stock scrolled inputs, not the resulting layout.
            constexpr unsigned owner=0x1780000, list=owner+2704, ctx=packet_context;
            const unsigned s=ld32(0x708610); // retail Upgrade Crystal name field
            check(s==0x9b71b8,"retail crystal source pointer");
            std::fill_n(g_ram+list,2288+20*40,0);
            st16(list-12,3);
            baseline(c);c.r[4].d[0]=list-16;call_native(c,0x31ad94);
            st16(list-10,c.r[2].w[0]);
            baseline(c);c.r[4].d[0]=list;c.r[5].d[0]=ld16(list-12);c.r[6].d[0]=20;
            c.r[7].d[0]=ld16(list-10);c.r[8].d[0]=list+2288;call_native(c,0x142ca8);
            check(ld32(list)==0x4207b0 && ld32(list+12)==10 && ld32(list+16)==6 && ld32(list+20)==4 &&
                  ld32(list+24)==20 && ld32(list+28)==5 && ld32(list+36)==list+2288,"retail inventory factory layout");
            st32(list+2144,3);
            const auto w=ld32(list)+(ld32(list+16)+ld32(list+20))*48;
            const auto command=ld32(list+36)+(ld32(list+2144)+1)*ld32(list+28)*8;
            st16(command,0);st16(command+2,3);st32(command+4,s); // name
            st16(command+8,1);st16(command+10,1);st32(command+12,1); // quantity
            st16(command+16,2);st16(command+18,0);st32(command+20,0); // icon
            st16(command+24,0);st16(command+26,4);st32(command+28,0x80808080); // tint
            st16(command+32,1);st16(command+34,2);st32(command+36,0x433dde80); // quantity tint
            baseline(c);c.r[4].d[0]=w;c.r[5].d[0]=command;c.r[6].d[0]=ld32(list+28);call_native(c,0x11e274);
            check(ld32(w+24)==s && ld32(w+48+16)==1 && ld32(w+48+20)==0x433dde80,"retail row command publication");
            ui::state.mode=at1_text::Mode::observe_only;
            vary_inventory_advances=true;
            enum class InventoryDraw { accepted, refused, foreign };
            for (auto kind : {InventoryDraw::accepted,InventoryDraw::refused,InventoryDraw::foreign}) {
                const bool refused=kind==InventoryDraw::refused,foreign=kind==InventoryDraw::foreign;
                ui::Target cached;
                for (unsigned i=0; ld8(s+i); i+=2) {
                    cached.ordinary.push_back(i);cached.target.push_back(ld8(s+i));cached.target.push_back(ld8(s+i+1));
                }
                prepare_cache(cached);
                baseline(c);const auto sp=c.r[29].w[0];
                st64(sp+2216,0x116480);st64(sp+2232,list);st64(sp+2280,0x1426b8);
                st64(sp+2352,0x14278c);st64(sp+2368,owner);st64(sp+2384,0x31ae04);
                st64(sp+2400,foreign?0x2c29f8:0x2c497c);
                st32(ctx+48,foreign?0:4);st32(0xc265dc,96);
                c.r[21].w[0]=w;c.r[22].w[0]=1728*16;c.r[30].w[0]=1824*16;c.r[23].w[0]=ctx;
                const auto before_draw=draws,before_flush=flushes;
                accept=!refused;yield_flush=true;rasterized.clear();
                c.pc=0x117164;
                const bool rejected=refused && rejected_native_label([&]{ps2::dispatch(c,0,0);},
                                                                     "owned native Items submission refused");
                if(!refused)ps2::dispatch(c,0,0);
                const auto object=sp+464, cell16=unsigned(ld16(object+22));
                check(cell16==18*16 && ld16(object+24)==cell16 && !ld16(object+26) &&
                      ld16(object+174)==100 && ld16(object+176)==100,"retail constructed cell geometry");
                check(ld32(w+24)==s && ld32(w+48+16)==1 &&
                      ld32(w+48+20)==0x433dde80,
                      "inventory draw changed original widget/quantity");
                check(refused ? rejected && c.r[29].w[0]==sp : c.pc==0x116480 && c.r[29].w[0]==sp+2224,
                      "inventory refusal resumed the guest writer or accepted draw lost its return");
                check(draws==before_draw+unsigned(!foreign) && flushes==before_flush && (ld32(ctx)>packets)==foreign,
                      "inventory ownership did not select exactly one glyph writer");
                if (foreign) {
                    check(rasterized.empty(),"foreign inventory owner entered the native painter");
                    check(ld32(sp-2160+16)==ld32(object+8)+std::u32string_view(U"アップグレイド").size()*cell16,
                          "stock AOT pen did not use one constructed 18px cell per glyph");
                } else {
                    check(ld32(ctx+48)==4,"native Items submission changed queued chrome");
                    check(rasterized==U"アップグレイド","factory-backed inventory name painted wrong source");
                    // Each test outline has the same ink but a different declared
                    // advance. Inspect the actual submitted 4× raster, not a
                    // separately calculated placement result.
                    const auto stride=presented.width*presented.raster_scale;
                    const auto scan=presented.rgba.data()+presented.height*presented.raster_scale/2*stride;
                    std::vector<unsigned> starts;
                    for(unsigned x=0;x<stride;++x)
                        if ((scan[x]>>24) && (!x || !(scan[x-1]>>24))) starts.push_back(x);
                    check(starts.size()==rasterized.size(),"native Items cell ink count");
                    for(unsigned i=1;i<starts.size();++i)
                        check(starts[i]-starts[i-1]==cell16/16*presented.raster_scale,
                              "native Items pen followed outline advances instead of the retail cell");
                }
            }
            // Same retail row/quantity, but a source-bound AT1UI01 label is
            // available. A successful native paint must consume it, not JP.
            ui::Target translated;
            translated.source=s;
            for(unsigned i=0;ld8(s+i);++i)translated.original.push_back(ld8(s+i));
            translated.original.push_back(0);
            constexpr std::u32string_view russian=U"Апгрейд";
            for(auto ch:russian){const auto pair=translated_glyph_cp932(ch);translated.target.insert(translated.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});}
            translated.target.push_back(0);ui::parse(translated,false);ui::parse(translated,true);
            const auto row=ui::state.targets.size();
            const auto key=std::pair{s,row};
            auto &sources=ui::state.static_sources;
            const auto where=std::lower_bound(sources.begin(),sources.end(),key);
            check(where==sources.end() || where->first!=s,"inventory fixture source is already indexed");
            const auto indexed=sources.insert(where,key);
            ui::state.targets.push_back(translated);ui::state.mode=at1_text::Mode::present;
            check(ui::binding() && ui::find_source(s)==ui::state.targets.size()-1,"bound retail target fixture not selected");
            prepare_cache(translated);
            baseline(c);const auto sp=c.r[29].w[0];
            st64(sp+2216,0x116480);st64(sp+2232,list);st64(sp+2280,0x1426b8);
            st64(sp+2352,0x14278c);st64(sp+2368,owner);st64(sp+2384,0x31ae04);st64(sp+2400,0x2c497c);
            st32(ctx+48,4);st32(0xc265dc,96);
            c.r[21].w[0]=w;c.r[22].w[0]=1728*16;c.r[30].w[0]=1824*16;c.r[23].w[0]=ctx;
            const auto before_ru=draws,before_flush=flushes;
            accept=true;rasterized.clear();c.pc=0x117164;ps2::dispatch(c,0,0);
            check(draws==before_ru+1 && flushes==before_flush && ld32(ctx)==packets && ld32(ctx+48)==4 &&
                  c.pc==0x116480 && c.r[29].w[0]==sp+2224 && rasterized==russian &&
                  ld32(w+24)==s && ld32(command+4)==s && ld32(w+48+16)==1,
                  "source-bound Items translation not consumed by the native row painter");
            sources.erase(indexed);
            ui::state.targets.pop_back();
            vary_inventory_advances=false;
            yield_flush=false;
            std::cout<<"INVENTORY_ROW factory=PASS retail_crystal=PASS scrolled_source=PASS mandatory_refusal=PASS no_graphics_flush=PASS foreign_guest_writer=PASS stock_native_18px_pen=PASS source_bound_ru=PASS\n";
        }
        auto label=mixed;
        check(!ink_reference::paint_label(U"アЖ A",native::LabelRole::menu_item,180*16,52*16,
                                   {0,0,181,448},0,96,raster,label) && label.rgba==mixed.rgba,
              "native scissor clipped a run or published partial ink");
        check(!ink_reference::paint_label(U"",native::LabelRole::menu_item,180*16,52*16,
                                   {0,0,640,448},0,96,raster,label),"empty source admitted");
        check(ink_reference::paint_label(U" ",native::LabelRole::menu_item,180*16,52*16,
                                  {0,0,640,448},0,96,raster,label) && label.rgba.empty(),"blank produced ink");
        native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;ui::state.mode=at1_text::Mode::present;
    }
    // IMxx executes the actual control dispatcher in measure mode. It bypasses
    // ordinary metrics/count48; count52 adds floor(iconWidth/D).
    constexpr unsigned context=0x1740000,token=0x1750000,consumed=0x1760000;
    for(unsigned id:{0u,3u,4u,7u,8u,9u,0x22u,0x23u}) {
        fresh(c,0);std::fill(g_ram+context,g_ram+context+2200,0);std::memcpy(g_ram+token,"IM00",5);
        st8(token+2,'0'+(id>>4));st8(token+3,'0'+(id&15));
        st32(context+36,token);st16(context+60,100);st16(context+62,100);st32(context+48,7);st32(context+52,2);
        st16(object_address+26,16);st16(object_address+28,8);
        baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=context;c.r[6].w[0]=object_address;c.r[7].w[0]=consumed;c.r[8].w[0]=1;
        auto metrics=ui::stats.metric_advances;call_native(c,0x133128);
        auto desc=ld32(0x58dfc8+4*id);auto width=ld16(desc+10)*16u,height=ld16(desc+12)*16u;
        check(ld32(consumed)==4 && ld32(context+16)==16+width,"native icon width/consume");
        check(ld16(object_address+130)==8+height && ld32(context+48)==7,"native icon height/ordinary count");
        check(ld32(context+52)==2+width/352 && ui::stats.metric_advances==metrics,"IM hit ordinary metric or wrong column count");
        if(id>=0x22u) {
            ui::Target page;page.controls.emplace_back(reinterpret_cast<char*>(g_ram+token),4);
            check(width==320&&height==352&&ui::admission(page,object_address),"Help type-15 Green Magic icon not admitted");
            st32(0x58dfc8+4*id,ld32(0x58dfc8));
            check(!ui::admission(page,object_address),"Help icon admitted an unrelated live descriptor");
            st32(0x58dfc8+4*id,desc);
        }
        std::cout<<"IM"<<id<<" fixed_width="<<width<<" fixed_height="<<height<<" column_increment="<<width/352<<"\n";
    }
    fresh(c,0);std::fill(g_ram+context,g_ram+context+2200,0);std::memcpy(g_ram+token,"SP20",5);
    st32(context+36,token);st16(context+60,100);st16(context+62,100);st32(context+16,10);st32(context+48,7);st32(context+52,2);
    baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=context;c.r[6].w[0]=object_address;c.r[7].w[0]=consumed;c.r[8].w[0]=1;call_native(c,0x133128);
    check(ld32(context+16)==42 && ld32(context+48)==7 && ld32(context+52)==2 && ld32(consumed)==4,"native SP20 fixed-unit/count semantics");
    native_input_prompt_checks(c);
    native_dialogue_font_admission();
    native_dialogue_transitions();
    // Actual live boot's card popup is copied by 13ed88's original strcpy into
    // its five fixed native slots. This reproduces that owner, not a C-string
    // byte alias. Core font metrics/shared allocation are controlled as above.
    constexpr unsigned copy_slot=0xc3fb98,copy_object=copy_slot+64;
    auto &popup=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.source==0xa40f40;});
    at1_text::config.mode=Mode::present;at1_text::config.proportional=true;
    at1_text::config.virtual_ascii=true;at1_text::config.font=ui::state.font;
    at1_text::config.blob=ui::state.blob;at1_text::config.guest_blob=0xe00000;
    at1_text::config.targets.emplace_back(); // activate the real core metric observer
    for(auto &m:at1_text::config.metrics)m={10,10};at1_text::config.blank={5,0};
    auto prepare_popup=[&](unsigned source,unsigned slot){
        baseline(c);c.r[4].w[0]=slot+64;call_native(c,0x131a8c);
        st16(slot,7);st32(slot+4,0x123456);st16(slot+86,352);st16(slot+88,352);st8(slot+94,26);
        baseline(c);c.r[29].w[0]-=112;st32(c.r[29].w[0]+104,0x13f3d8);
        c.r[17].w[0]=slot;c.r[30].w[0]=source;c.r[2].w[0]=0;
    };
    auto run_popup=[&]{
        c.pc=0x13f2ac;bool boundary=false;
        try{ps2::dispatch(c,0,0);}catch(const std::runtime_error &e){boundary=std::string(e.what())=="EXPECTED copied UI measure boundary 13f2f4";if(!boundary)throw;}
        check(boundary,"copied UI native producer did not reach measurement boundary");
    };
    prepare_popup(popup.source,copy_slot);
    const auto popup_measures=ui::stats.measurements,popup_metrics=ui::stats.metric_advances;
    run_popup();
    const auto popup_pointer=ld32(copy_object);
    check(popup_pointer!=copy_slot+244 && popup_pointer==at1_text::slots[0].pointer,"live copied UI silently stayed Japanese");
    check(equal_guest(copy_slot+244,popup.original),"copied UI changed original source buffer");
    check(ui::stats.measurements==popup_measures+1 && ui::stats.metric_advances>popup_metrics,"copied UI measure/metric consumers unobserved");
    check(ld8(copy_object+30)==255 && at1_text::slots[0].metric,"copied UI bypassed core word planner");
    prepare_cache(popup);baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=copy_object;
    const auto popup_draws=ui::stats.draws;call_native(c,0x13233c);
    check(ui::stats.draws==popup_draws+1 && ld32(copy_object)==popup_pointer && ui::state.scopes.empty(),"copied UI draw rewrote/lost derived pointer");
    check(ld32(packet_context)>packets,"copied UI produced no original native draw packets");
    {
        // Same copy and real source-bound Russian derived layout, now entering
        // the actual dialogue owner rather than a foreign generic draw caller.
        using namespace menu_draw_fixture;
        const auto prior=draws;
        native::install(submit,nullptr);ui::label_font=raster;
        std::fill_n(g_ram+0xc2ead0,210*4,0);rasterized.clear();
        draw_dialogue_tail(255,false);
        check(draws==prior+1 && ld32(packet_context)==packets && ld32(copy_object)==popup_pointer &&
              ui::state.scopes.empty() && rasterized.find_first_of(U"абвгдежзийклмнопрстуфхцчшщъыьэюя")!=std::u32string::npos,
              "owned Russian dialogue failed to use the native decoded layout/close its scope");
        native::install(nullptr,nullptr);prepare_cache(popup);
        draw_dialogue_tail(255,false);
        const auto scopes_before=ui::stats.draws;
        native::install(submit,nullptr);prepare_cache(popup);accept=false;
        const bool rejected=rejected_native_dialogue([&]{draw_dialogue_tail(255,false);});
        accept=true;
        check(rejected && draws==prior+2 && ui::stats.draws==scopes_before+1 &&
              ld32(copy_object)==popup_pointer && ld32(packet_context)==packets,
              "mandatory Russian body rejection entered the retired glyph writer");
        ui::state.scopes.clear(); // fixture-only reset after simulated termination
        std::cout<<"TRANSLATED_DIALOGUE_REFUSAL mandatory_refusal=PASS single_scope=PASS derived_pointer=PASS\n";
        native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
    }
    // Reusing the same slot/source/bytes must be a NEW generation, including
    // when its per-slot derived pointer is intentionally recycled by core.
    const auto first_generation=ui::state.copies[0].generation;
    prepare_popup(popup.source,copy_slot);run_popup();
    check(ui::state.copies[0].generation>first_generation && ui::state.copies[0].pointer==popup_pointer,"copied UI generation reused");
    for(unsigned i=1;i<5;++i){prepare_popup(popup.source,copy_slot+i*480);run_popup();check(ui::state.copies[i].generation,"copied UI slot coverage");}
    // The copy bridge never owns r15. Core's registered layout must still be
    // the only metric writer; compare its exact advance at a real scoped leaf.
    baseline(c);c.r[4].w[0]=copy_object;ui::observe(c,0x132af0);
    c.r[16].w[0]=copy_object;c.r[29].w[0]-=2176;
    st32(c.r[29].w[0]+36,popup_pointer+at1_text::slots[0].offsets[0]);st16(c.r[29].w[0]+60,100);c.r[15].w[0]=352;
    ui::metric(c,0x132cd8);check(c.r[15].w[0]==352,"UI double-wrote core derived metric");
    at1_text::metric_advance(c,0x132cd8);check(c.r[15].w[0]==at1_text::slots[0].advances[0],"core derived metric was lost");
    c.r[17].w[0]=copy_slot;
    bool active_revoke=false;try{ui::copied_dialogue(c);}catch(const std::runtime_error &e){active_revoke=std::string(e.what()).find("reuse active UI")!=std::string::npos;}
    check(active_revoke,"copied UI active generation reuse was not fatal");
    c.r[16].w[0]=copy_object;ui::observe(c,0x132e34);check(ui::state.scopes.empty(),"copied UI manual scope cleanup");
    auto byte=ld8(popup_pointer);st8(popup_pointer,byte^1);baseline(c);c.r[4].w[0]=copy_object;
    bool immutable_drift=false;try{ui::observe(c,0x132af0);}catch(const std::runtime_error &e){immutable_drift=std::string(e.what()).find("layout drift")!=std::string::npos;}
    st8(popup_pointer,byte);check(immutable_drift,"copied UI derived-layout drift admitted");
    // A copied JP byte match at another original pointer grants no identity.
    std::copy(popup.original.begin(),popup.original.end(),g_ram+0x1750000);
    prepare_popup(0x1750000,copy_slot);const auto previous_matches=ui::stats.matched;run_popup();
    check(!ui::state.copies[0].generation && !at1_text::slots[0].pointer && ld32(copy_object)==copy_slot+244 && ui::stats.matched==previous_matches,"unknown copied source inherited UI generation");
    st32(copy_object,popup_pointer);baseline(c);c.r[4].w[0]=copy_object;ui::observe(c,0x132af0);
    check(ui::stats.matched==previous_matches && ui::state.scopes.empty(),"revoked copied layout pointer re-admitted");
    // Prepare the authentic post-strcpy seam for narrow refusal/mode tests.
    auto post_copy=[&]{
        prepare_popup(popup.source,copy_slot);c.r[4].w[0]=copy_slot+244;c.r[5].w[0]=popup.source;
        call_native(c,0x3d6f50);c.r[16].w[0]=copy_slot+244;c.r[31].w[0]=0x13f2e8;
    };
    for(unsigned negative=0;negative<6;++negative){
        post_copy();
        if(negative==0)c.r[28].w[0]^=4;
        if(negative==1)st32(c.r[29].w[0]+104,0x13f3dc);
        if(negative==2)c.r[16].w[0]++;
        if(negative==3)st8(copy_slot+244,ld8(copy_slot+244)^1);
        if(negative==4)st16(copy_slot,0xffff);
        if(negative==5)st16(copy_object+22,0); // helper geometry refusal
        const auto original_register=c.r[16].w[0];ui::copied_dialogue(c);
        check(!ui::state.copies[0].generation && c.r[16].w[0]==original_register,"copied UI identity/frame/geometry refusal mutated caller");
    }
    post_copy();ui::state.mode=Mode::observe_only;auto copy_cpu=c;
    const auto old_n=ld8(copy_object+30);ui::copied_dialogue(c);
    check(!std::memcmp(&copy_cpu,&c,sizeof c) && ld8(copy_object+30)==old_n && !ui::state.copies[0].generation,"copied UI observe-only mutated native state");
    ui::state.mode=Mode::present;
    // Measure the first PC save warning through the original native copy.
    // The authored line breaks must survive without the console wordmark.
    auto &checking=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.source==0xa40a58;});
    prepare_popup(checking.source,copy_slot);const auto first_refusals=ui::stats.refusals,first_measure=ui::stats.measurements;run_popup();
    check(ui::stats.refusals==first_refusals && ui::stats.measurements==first_measure+1 && ui::state.copies[0].generation && ld32(copy_object)!=copy_slot+244 && equal_guest(copy_slot+244,checking.original),"first PC save warning failed source-preserving measurement");
    const auto &planned=at1_text::slots[0].layout;std::size_t protected_at=0;
    constexpr std::string_view wordmark="IM08SP20IM07SP80IM09SP02IM08SP04";
    check(std::search(planned.begin(),planned.end(),wordmark.begin(),wordmark.end())==planned.end(),"copied PC warning contains the console wordmark");
    for(const auto &control:checking.controls){
        auto found=std::search(planned.begin()+protected_at,planned.end(),control.begin(),control.end());
        check(found!=planned.end(),"first copied UI planner removed/reordered protected controls");protected_at=std::size_t(found-planned.begin())+control.size();
    }
    std::cout<<"COPIED_UI native_slots=5 generation_renewal=PASS measure_draw=PASS no_double_metric=PASS revocation=PASS refusal_controls=6 mode_inert=PASS first_pc_warning_measure=PASS late_external_publication=PASS\n";
    // Unknown pointer (even with identical bytes) is not source-bound; source
    // corruption, font/entry drift and formatting templates stay original.
    auto &first=ui::state.targets[0];std::copy(first.original.begin(),first.original.end(),g_ram+0x1750000);
    fresh(c,0x1750000);auto old=ld32(object_address);check(!ui::wants_buffer(c,0x132af0),"content-only source match");ui::observe(c,0x132af0);check(ld32(object_address)==old,"unknown pointer mutated");
    fresh(c,first.source);st8(first.source,ld8(first.source)^1);ui::observe(c,0x132af0);check(ld32(object_address)==first.source,"corrupt source admitted");st8(first.source,first.original[0]);
    auto &templ=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.format;});fresh(c,templ.source);ui::observe(c,0x132af0);check(ld32(object_address)==templ.source,"printf template treated as rendered string");
    // Earlier late-publication coverage intentionally seeded this same target.
    // Start the missing-publication negative from genuinely absent bytes.
    std::fill_n(g_ram+0x1770000,first.target.size(),0);
    check(ui::bind_external(1,0x1750000,first.original,0x1770000,first.target,why)==false,"unpublished external target");
    std::copy(first.target.begin(),first.target.end(),g_ram+0x1770000);
    check(ui::bind_external(1,0x1750000,first.original,0x1770000,first.target,why),why.c_str());
    fresh(c,0x1750000);c.r[4].w[0]=object_address;call_native(c,0x132af0);ui::unbind_external(1);
    fresh(c,0x1750000);check(!ui::wants_buffer(c,0x132af0),"expired external generation reused");
    std::size_t at=0;
    for(const auto &t:ui::state.targets)if(!t.external){
        check(t.original.size()<=originals.size()-at,"source totals");
        check(std::equal(t.original.begin(),t.original.end(),originals.begin()+at),"source identity changed");
        check(equal_guest(t.source,t.original),"source ELF C-string was written");
        at+=t.original.size();
    }
    check(at==originals.size(),"source totals");
    // Direct multiline UI: exercise the actual observe / measure / draw /
    // unwind owners with a controlled source-bound row and proportional
    // glyphs. The stock Japanese source occupies three eight-cell rows.
    {
        constexpr unsigned source=0x1750000,target=0x1770000;
        ui::Target body;body.source=source;body.pointer=target;
        for(unsigned i=0;i<24;++i)body.original.insert(body.original.end(),{0x82,0xa0});
        body.original.push_back(0);
        for(char32_t ch:std::u32string(U"Резко опускает меч. Ударная волна наносит урон цели.")){
            auto pair=translated_glyph_cp932(ch);body.ordinary.push_back(unsigned(body.target.size()));
            body.target.insert(body.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        }
        body.target.push_back(0);
        std::copy(body.original.begin(),body.original.end(),g_ram+source);
        std::copy(body.target.begin(),body.target.end(),g_ram+target);
        // Insert before the retired external suffix, preserving the static
        // roster and index invariant; this is the final fixture in the suite.
        const auto row=ui::state.static_sources.size();
        ui::state.targets.insert(ui::state.targets.begin()+row,body);
        ui::state.static_sources.emplace_back(source,row);
        std::sort(ui::state.static_sources.begin(),ui::state.static_sources.end());
        ui::state.flow_offset=unsigned(ui::state.blob.size());
        ui::state.blob.resize(ui::state.blob.size()+ui::flow_slots*ui::flow_stride,0);
        const auto scratch=ui::state.base+ui::state.flow_offset;
        std::fill_n(g_ram+scratch,ui::flow_slots*ui::flow_stride,0);
        fresh(c,source,8);st16(object_address+28,48);
        auto box=ui::direct_flow_box(body,object_address);
        check(box && box->width==8*352 && box->height==3*400,"direct multiline source envelope");
        auto before_measure=ui::stats.measurements;
        c.r[4].w[0]=object_address;call_native(c,0x132af0);
        check(ui::stats.measurements==before_measure+1 && ld32(object_address)==source &&
              ld8(object_address+30)==8 && ld16(object_address+22)==352 &&
              ld16(object_address+48)<=3 && ld16(object_address+48)>0 && ui::state.scopes.empty(),
              "direct multiline measure did not fit or restore stock geometry");
        Bytes saved(g_ram+object_address+48,g_ram+object_address+174);
        prepare_cache(body);
        c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
        const auto before_draw=ui::stats.draws;
        call_native(c,0x13233c);
        check(ui::stats.draws==before_draw+1 && ld32(packet_context)>packets &&
              ld32(object_address)==source && ld8(object_address+30)==8 &&
              std::equal(saved.begin(),saved.end(),g_ram+object_address+48) &&
              ui::state.scopes.empty() && std::all_of(g_ram+scratch,g_ram+scratch+ui::flow_stride,[](auto b){return !b;}),
              "direct multiline draw/measure plan or scoped restoration drift");
        check(ui::state.flow_cache.size()==1,"measure/draw did not share cached plan");
        // The width cannot be inferred from a foreign centered style.
        st8(object_address+4,1);check(!ui::direct_flow_box(body,object_address),"foreign centered style admitted");
        std::cout<<"DIRECT_UI_FLOW measure_draw=PASS source_envelope=PASS scratch_retirement=PASS\n";
        // A plain, fully revealed description (e.g. an item card body)
        // can use a compact square cell without enlarging the two stock rows.
        ui::Target longer;longer.source=0x1750800;longer.pointer=0x1770800;
        longer.original.assign(body.original.begin(),body.original.begin()+32);longer.original.push_back(0);
        for(const auto ch:std::u32string(U"Слово слово слово слово слово слово слово слово")) {
            const auto pair=translated_glyph_cp932(ch);longer.ordinary.push_back(unsigned(longer.target.size()));
            longer.target.insert(longer.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        }
        longer.target.push_back(0);
        std::copy(longer.original.begin(),longer.original.end(),g_ram+longer.source);
        std::copy(longer.target.begin(),longer.target.end(),g_ram+longer.pointer);
        const auto compact_row=ui::state.static_sources.size();
        ui::state.targets.insert(ui::state.targets.begin()+compact_row,longer);
        ui::state.static_sources.emplace_back(longer.source,compact_row);
        std::sort(ui::state.static_sources.begin(),ui::state.static_sources.end());
        fresh(c,longer.source,8);st16(object_address+28,48);st8(object_address+31,255);
        const auto original_box=ui::direct_flow_box(longer,object_address);
        check(original_box && original_box->height==2*400,"static body original aperture");
        ui::flow::Fit impossible; // authored style cannot fit the complete translated run
        check(!ui::flow::fit_box(*original_box,[&](unsigned cell,ui::flow::Layout &out) {
            return ui::plain_plan(longer,cell,original_box->width,out,false,ui::flow::Wrap::readable,2);
        },impossible),"static compact body fixture does not overflow authored style");
        const auto measured=ui::stats.measurements;
        c.r[4].w[0]=object_address;call_native(c,0x132af0);
        const auto &compact=ui::state.flow_cache.at({unsigned(compact_row),8*352,2*400,352,352,48,3});
        check(ui::stats.measurements==measured+1 && compact && !compact->excerpt && compact->cell_x==compact->cell_y &&
              compact->cell_x<352 && compact->cell_y+compact->gap==400 && compact->layout.lines==2 &&
              compact->layout.offsets.size()==longer.ordinary.size(),"static body failed complete compact fit");
        prepare_cache(longer);c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
        const auto draws=ui::stats.draws;call_native(c,0x13233c);
        check(ui::stats.draws==draws+1 && ld32(object_address)==longer.source && ld16(object_address+22)==352 &&
              ld16(object_address+24)==352 && ld16(object_address+28)==48 && ui::state.scopes.empty(),
              "static body draw diverged from measure or left compact guest style behind");
        std::cout<<"STATIC_UI_FLOW authored_overflow=PASS complete_compact=PASS exact_restoration=PASS\n";
    }
    // Exact Impulse source from the authenticated ELF, full canonical RU
    // translation and an oversized edit at the same nine-column widget.
    {
        namespace db=::at1::database;
        const auto descriptions=db::physical_descriptions(db::retail::from_image(elf));
        const auto live_descriptions=db::physical_descriptions(ui::live_database());
        const auto retail=ui::address(0x8a3600,63),title=ui::address(0x8a35f0,1);
        check(db::is_physical_description(descriptions,db::retail::text_id(retail)) &&
              !db::is_physical_description(descriptions,db::retail::text_id(title)) &&
              db::is_physical_description(live_descriptions,retail) && !db::is_physical_description(live_descriptions,title),
              "skill description roster must exclude its title");
        const Bytes original(g_ram+retail,g_ram+retail+63);
        check(original.back()==0 && ui::flow::stock_plain_rows(original,9)==4,"retail Impulse source envelope");
        // The authoring hint must be normalized before any guest/font
        // publication, without inventing a glyph or changing its advance.
        {
            ui::Target marked;marked.original=original;
            const auto a=translated_glyph_cp932(U'А'),b=translated_glyph_cp932(U'Б');
            marked.target={std::uint8_t(a>>8),std::uint8_t(a),0xf0,0xa2,
                           std::uint8_t(b>>8),std::uint8_t(b),0};
            ui::parse(marked,false);ui::parse(marked,true);
            check(marked.join_offsets==std::vector<std::uint32_t>{2} &&
                  marked.target[2]==0xf0 && marked.target[3]==0x40,"UI semantic hint leaked into guest glyph bytes");
            const auto measured=ui::plain_tokens(marked,288,false,ui::flow::Wrap::readable);
            check(measured && measured->size()==3 && (*measured)[1].space && (*measured)[1].join_space &&
                  (*measured)[1].advance>0 && !(*measured)[1].ink,"UI semantic hint lost during tokenization");
        }
        const auto add=[&](unsigned source,unsigned target,std::u32string_view text) {
            ui::Target t;t.source=source;t.pointer=target;t.original=original;t.skill_description=true;
            for(char32_t ch:text) {
                const auto pair=translated_glyph_cp932(ch);
                t.ordinary.push_back(unsigned(t.target.size()));
                t.target.insert(t.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
            }
            t.target.push_back(0);
            std::copy(t.original.begin(),t.original.end(),g_ram+source);
            std::copy(t.target.begin(),t.target.end(),g_ram+target);
            const auto index=ui::state.static_sources.size();
            ui::state.targets.insert(ui::state.targets.begin()+index,std::move(t));
            ui::state.static_sources.emplace_back(source,index);
            std::sort(ui::state.static_sources.begin(),ui::state.static_sources.end());
            return index;
        };
        const auto first=add(0x1751000,0x1771000,U"Резко опускает меч. Ударная волна наносит цели средний физический урон и урон ветром.");
        std::u32string excessive;
        for(unsigned i=0;i<36;++i)excessive+=U"Слово ";
        const auto second=add(0x1752000,0x1772000,excessive);
        ui::state.flow_cache.clear();ui::state.skill_flow_profiles.clear();
        const auto measure=[&](std::size_t row) {
            const auto &entry=ui::state.targets[row];
            fresh(c,entry.source,9);st8(object_address+31,255);st16(object_address+28,48);
            const auto before=ui::stats.measurements;
            c.r[4].w[0]=object_address;call_native(c,0x132af0);
            check(ui::stats.measurements==before+1 && ld16(object_address+48)>0 && ld16(object_address+48)<=4 &&
                  ld32(object_address)==entry.source && ld16(object_address+22)==352 && ld16(object_address+24)==352 &&
                  ld16(object_address+28)==48 && ld8(object_address+30)==9 && ui::state.scopes.empty(),
                  "skill role lost localized measure or original geometry");
            const auto &plan=ui::state.flow_cache.at({unsigned(row),9*352,4*400,352,352,48,1});
            check(bool(plan) && plan->cell_x==plan->cell_y && plan->cell_y+plan->gap==400,
                  "skill role distorted glyphs or changed vertical pitch");
            return plan;
        };
        fresh(c,ui::state.targets[second].source,9);st8(object_address+31,255);st16(object_address+28,48);
        const auto foreign_measure=ui::stats.measurements;
        c.r[4].w[0]=object_address;call_native(c,0x132af0);
        check(ui::stats.measurements==foreign_measure &&
              !ui::state.flow_cache.at({unsigned(second),9*352,4*400,352,352,48,1}),
              "an unrelated measure call truncated a Skill description");
        const auto impulse=measure(first);
        check(!impulse->excerpt && ui::state.skill_flow_profiles.size()==1,
              "skill family did not retain one profile/full Impulse");
        Bytes unwrapped;
        for(std::size_t at=0;at+1<impulse->layout.bytes.size();at+=2)
            if(impulse->layout.bytes[at]!='C' || impulse->layout.bytes[at+1]!='R')
                unwrapped.insert(unwrapped.end(),impulse->layout.bytes.begin()+at,impulse->layout.bytes.begin()+at+2);
        unwrapped.push_back(0);
        check(unwrapped==ui::state.targets[first].target,"Impulse lost translated content");
        const auto &entry=ui::state.targets[first];
        prepare_cache(entry);c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
        const auto before=ui::stats.draws;
        call_native(c,0x13233c);
        check(ui::stats.draws==before+1 && ld32(packet_context)>packets &&
              ld32(object_address)==entry.source && ld16(object_address+22)==352 &&
              ld16(object_address+24)==352 && ui::state.scopes.empty(),"skill role draw diverged from measure");
        std::cout<<"SKILL_DESCRIPTION_FLOW real_source=PASS full_russian=PASS common_profile=PASS\n";
        // The real card owns four rows even if the Japanese description
        // happened to occupy fewer. Do not apply that capacity elsewhere.
        const auto short_row=add(0x1753000,0x1773000,U"Резко опускает меч. Ударная волна наносит цели средний физический урон и урон ветром.");
        auto &short_text=ui::state.targets[short_row];
        short_text.original.resize(35);
        short_text.original.back()=0;
        std::copy(short_text.original.begin(),short_text.original.end(),g_ram+short_text.source);
        const auto setup_card=[&](const ui::Target &target,unsigned parent){
            fresh(c,target.source,9);
            st16(object_address+22,18*16);st16(object_address+24,18*16);st16(object_address+28,6*16);
            c.r[29].w[0]=object_address-464;
            const auto sp=c.r[29].w[0];
            c.r[31].w[0]=0x117640;c.r[21].w[0]=0x436110;
            c.r[22].w[0]=1728*16;c.r[30].w[0]=1824*16;
            st32(object_address+8,c.r[22].w[0]+13*16);st32(object_address+12,c.r[30].w[0]+83*16);
            st32(sp+2216,0x1163f4);st32(sp+2256,0x11907c);st32(sp+2272,0x32a198);st32(sp+2328,parent);
            st32(0x436120,0x609);st32(0x436128,target.source);
        };
        setup_card(short_text,0x1cf528);
        const auto stock=ui::direct_flow_box(short_text,object_address);
        check(stock && stock->height==2*24*16 && !ui::skill_card_draw(c,object_address),
              "foreign caller acquired extra Skill-card rows");
        const auto draw_card=[&](std::size_t row){
            const auto &target=ui::state.targets[row];setup_card(target,0x1cf524);
            check(ui::skill_card_draw(c,object_address),"authenticated Skill-card writer not admitted");
            // An excerpt adds ellipsis ink that is absent from the input row.
            prepare_cache(target,translated_glyph_cp932(U'…'));
            c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
            const auto draws=ui::stats.draws;
            c.pc=0x13233c;c.budget=5000000;
            for(unsigned turn=0;c.pc!=0x117640 && turn<10000;++turn)ps2::dispatch(c,0,0);
            const auto &card=ui::state.flow_cache.at({unsigned(row),9*18*16,4*24*16,18*16,18*16,6*16,2});
            check(card && c.pc==0x117640 && ui::stats.draws==draws+1 && ld32(packet_context)>packets &&
                  ld32(object_address)==target.source && ld32(object_address+12)==1824*16+83*16 &&
                  ld16(object_address+22)==18*16 && ld16(object_address+24)==18*16 &&
                  ld16(object_address+28)==6*16 && ui::state.scopes.empty(),
                  "Skill card should draw within four rows and restore the guest widget");
            return card;
        };
        const auto full_card=draw_card(short_row);
        // Verify the visible row relationship instead of a private Token bit.
        // Inserted line breaks must not split a one-letter conjunction from
        // the next word. Every translated source pair is still consumed.
        const auto conjunction=translated_glyph_cp932(U'и');
        const auto blank=translated_glyph_cp932(U' ');
        const auto verify_links=[&](const Bytes &body,const Bytes &laid) {
            std::vector<unsigned> rows;
            Bytes restored;
            unsigned row=0;
            for(std::size_t at=0;at+1<laid.size();at+=2) {
                if(laid[at]=='C' && laid[at+1]=='R'){++row;continue;}
                restored.insert(restored.end(),laid.begin()+at,laid.begin()+at+2);
                rows.push_back(row);
            }
            restored.push_back(0);
            check(restored==body,"Skill layout lost or changed translated content");
            const auto pair=[&](std::size_t i){return unsigned(body[2*i])*256+body[2*i+1];};
            unsigned linked=0;
            for(std::size_t i=1;i+2<rows.size();++i)
                if(pair(i-1)==blank && pair(i)==conjunction && pair(i+1)==blank && pair(i+2)!=blank) {
                    check(rows[i]==rows[i+2],"Skill layout split conjunction from its next word");++linked;
                }
            check(linked==1,"Skill linking-word witness missing");
        };
        verify_links(ui::state.targets[short_row].target,full_card->layout.bytes);
        // The real adapter must also preserve the relation under pressure:
        // this aperture fits exactly the first word and conjunction, or the
        // conjunction and next word, but not all three words together.
        ui::Target narrow;
        for(char32_t ch:std::u32string_view(U"Ааа и ббб")) {
            const auto pair=translated_glyph_cp932(ch);
            narrow.target.insert(narrow.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        }
        narrow.target.push_back(0);
        const auto measured=ui::plain_tokens(narrow,288,false,ui::flow::Wrap::readable);
        check(measured && measured->size()==9,"Skill narrow witness metrics missing");
        unsigned width=0;
        for(unsigned i=0;i<5;++i)width+=(*measured)[i].advance;
        ui::flow::Layout narrow_layout;
        check(ui::plain_plan(narrow,288,width,narrow_layout,false,ui::flow::Wrap::readable,2)==ui::flow::Error::none &&
              narrow_layout.lines==2,"Skill narrow witness did not wrap into two rows");
        verify_links(narrow.target,narrow_layout.bytes);
        unsigned words=0;bool in_word=false;
        const auto &laid=full_card->layout.bytes;
        for(std::size_t at=0;at+1<laid.size();at+=2) {
            if(laid[at]=='C' && laid[at+1]=='R') {
                check(words>=2,"avoidable single-word Skill row");words=0;in_word=false;continue;
            }
            const bool space=laid[at]==std::uint8_t(blank>>8) && laid[at+1]==std::uint8_t(blank);
            if(!space && !in_word)++words;
            in_word=!space;
        }
        check(words>=2,"avoidable orphan word in last Skill row");
        const auto overflow=draw_card(second);
        const auto pair=translated_glyph_cp932(U'…');
        const auto &bytes=overflow->layout.bytes;
        check(!full_card->excerpt && overflow->excerpt && overflow->cell_x==full_card->cell_x &&
              full_card->cell_x==full_card->cell_y && overflow->cell_x==overflow->cell_y &&
              full_card->cell_y+full_card->gap==24*16 && overflow->cell_y+overflow->gap==24*16 &&
              bytes.size()>=3 && bytes[bytes.size()-3]==std::uint8_t(pair>>8) && bytes[bytes.size()-2]==std::uint8_t(pair),
              "Skill card lost the full description or the marked, same-profile excerpt");
        std::cout<<"SKILL_CARD_APERTURE owner=PASS foreign_caller=PASS full_draw=PASS marked_excerpt=PASS\n";
    }
    ui::report();std::cout<<"PASS admitted=264 measured="<<measured<<" drawn_cache_hit="<<drawn<<" packet_bytes="<<draw_packets<<" menu_labels=14 name_selector=8 IM_measure=6; controlled font/cache/heap, NOT game/GDI/GS\n";
#endif
#endif
    return 0;
} catch(const std::exception &e){std::cerr<<"UI FAIL: "<<e.what()<<"\n";return 1;}}
