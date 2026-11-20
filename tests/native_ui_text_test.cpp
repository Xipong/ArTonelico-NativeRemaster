// CPU-only native observer: actual generated instruction slices, controlled
// memory/font/cache/packet state. No game launch, fake native success or GS ack.
#include "../native/at1_text_overlay.cpp"
#include "../native/at1_ui_text.cpp"
#include "ps2/generated.hpp"
#include "at1_input_prompts.hpp"
#include <iostream>
#include <set>
using namespace ps2;
using namespace ps2::at1_text;
void check(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
void baseline(Cpu &c){c={};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=0x1800000;c.budget=5000000;}

namespace ui = ps2::at1_ui_text;
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("unexpected memory watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("unexpected MMIO ld8");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("unexpected MMIO ld16");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("unexpected MMIO ld32");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("unexpected MMIO st8");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("unexpected MMIO st16");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected MMIO st32");}
bool preempt(Cpu&){throw std::runtime_error("unexpected scheduler boundary");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("unexpected MMIO ld64");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("unexpected MMIO st64");}
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("unexpected MMIO ld128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("unexpected MMIO st128");}
void breakpoint(Cpu&,std::uint32_t pc){throw std::runtime_error("unexpected native breakpoint "+std::to_string(pc));}
std::uint32_t cfc2(Cpu&,std::uint32_t){throw std::runtime_error("unexecuted VU control boundary");}
}
namespace ps2::kernel {
bool allocate_text_blob(Cpu&,std::uint32_t,std::uint32_t,std::span<const TextProtectedSpan>,std::uint32_t&,std::string&) {
    throw std::runtime_error("unexecuted checked allocator boundary");
}
}
#ifndef UI_TEST_CORE_HAS_SHARED_HEAP
namespace ps2::at1_text {
bool reserve_external_text_blob(std::span<const std::uint8_t>,std::uint32_t&,std::string&){throw std::runtime_error("unexecuted shared heap reserve boundary");}
bool ensure_external_text_blob(Cpu&,std::uint32_t,std::string&){throw std::runtime_error("unexecuted shared heap ensure boundary");}
std::uint32_t external_text_address(std::uint32_t,std::size_t){throw std::runtime_error("unexecuted shared heap address boundary");}
}
#endif
constexpr unsigned object_address=0x1700000,packet_context=0x1710000,packets=0x1720000;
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
void prepare_cache(const ui::Target &t) {
    std::fill(g_ram+0xc2ead0,g_ram+0xc2ead0+210*4,0);
    unsigned index=0;std::set<unsigned> seen;
    for(auto at:t.ordinary) {
        auto pair=t.target[at]*256u+t.target[at+1];if(!seen.insert(pair).second)continue;
        check(index<210,"fixture cache capacity");auto entry=0xc2ead0+index++*4;
        st8(entry,2);st8(entry+1,0);st16(entry+2,pair);
    }
    // Already resident cache/texture is controlled; this lane proves original
    // cache-hit draw packet construction, NOT font upload/actual GS texture.
    st8(0xa76fb2,0);st8(0xa76fb3,0);
    std::fill(g_ram+packet_context,g_ram+packet_context+256,0);
    std::fill(g_ram+packets,g_ram+packets+16384,0);
    st32(packet_context,packets);
}
#include "native_input_prompt_checks.hpp"
int main(int argc,char **argv) {try {
#ifdef UI_TEST_NEMO_LABELS
    check(argc==4,"ELF PACKAGE_OR_DASH TARGET_HEX");
#else
    check(argc==3,"ELF PACKAGE");
#endif
    auto elf=at1_text::read_file(argv[1],16u<<20);
    // Load all authentic PT_LOAD bytes into normal guest RAM, no code patches.
    auto ph=at1_text::word(elf,28);auto count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i) {
        auto off=ph+32*i;if(at1_text::word(elf,off)!=1)continue;
        auto file=at1_text::word(elf,off+4),va=at1_text::word(elf,off+8),n=at1_text::word(elf,off+16);
        check(va+n<=kRamSize&&file+n<=elf.size(),"ELF fixture span");std::copy(elf.begin()+file,elf.begin()+file+n,g_ram+va);
    }
    at1_text::NativeFontConfig font;std::string why;
#ifdef UI_TEST_NEMO_LABELS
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
    check(ui::configure(argv[2],elf,at1_text::Mode::observe_only,font,why),why.c_str());
    check(ui::state.targets.size()==264 && ui::stats.deferred_templates==1,"native 264 row admission");
    check(std::find(ui::state.glyphs.begin(),ui::state.glyphs.end(),U'…')!=ui::state.glyphs.end(),"choice punctuation absent from no-ellipsis UI prewarm domain");
    Cpu c{};fresh(c,ui::state.targets[0].source);auto before=c;
    auto pointer=ld32(object_address);check(!ui::observe(c,0x132af0),"UI observe must fall through");
    check(!std::memcmp(&before,&c,sizeof c)&&ld32(object_address)==pointer,"observe-only mutation");
    // Manual publication is a controlled heap boundary, not an allocator proof.
    ui::state.mode=at1_text::Mode::present;ui::state.proportional=true;
    for(auto ch:ui::state.glyphs) {
        auto pair=translated_glyph_cp932(ch);
        ui::state.metrics.emplace_back(pair,NativeGlyphMetrics{ch==' '?5:10,ch==' '?0:10});
    }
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
    ui::unbind_external(1005);ui::state.targets.pop_back(); // isolate later row census
    Bytes originals;for(auto &t:ui::state.targets)originals.insert(originals.end(),t.original.begin(),t.original.end());
    unsigned measured=0,drawn=0,draw_packets=0;
    for(auto &t:ui::state.targets) {
        if(t.format)continue;
        fresh(c,t.source);c.r[4].w[0]=object_address;auto measure_before=ui::stats.measurements;auto metric_before=ui::stats.metric_advances;
        call_native(c,0x132af0);
        check(ui::stats.measurements==measure_before+1,"target silently fell back to Japanese measure");
        auto owned=std::count_if(t.ordinary.begin(),t.ordinary.end(),[&](auto at){return ui::scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))!=0;});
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
    // IMxx executes the actual control dispatcher in measure mode. It bypasses
    // ordinary metrics/count48; count52 adds floor(iconWidth/D).
    constexpr unsigned context=0x1740000,token=0x1750000,consumed=0x1760000;
    for(unsigned id:{0u,3u,4u,7u,8u,9u}) {
        fresh(c,0);std::fill(g_ram+context,g_ram+context+2200,0);std::memcpy(g_ram+token,"IM00",5);st8(token+3,'0'+id);
        st32(context+36,token);st16(context+60,100);st16(context+62,100);st32(context+48,7);st32(context+52,2);
        st16(object_address+26,16);st16(object_address+28,8);
        baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=context;c.r[6].w[0]=object_address;c.r[7].w[0]=consumed;c.r[8].w[0]=1;
        auto metrics=ui::stats.metric_advances;call_native(c,0x133128);
        auto desc=ld32(0x58dfc8+4*id);auto width=ld16(desc+10)*16u,height=ld16(desc+12)*16u;
        check(ld32(consumed)==4 && ld32(context+16)==16+width,"native icon width/consume");
        check(ld16(object_address+130)==8+height && ld32(context+48)==7,"native icon height/ordinary count");
        check(ld32(context+52)==2+width/352 && ui::stats.metric_advances==metrics,"IM hit ordinary metric or wrong column count");
        std::cout<<"IM"<<id<<" fixed_width="<<width<<" fixed_height="<<height<<" column_increment="<<width/352<<"\n";
    }
    fresh(c,0);std::fill(g_ram+context,g_ram+context+2200,0);std::memcpy(g_ram+token,"SP20",5);
    st32(context+36,token);st16(context+60,100);st16(context+62,100);st32(context+16,10);st32(context+48,7);st32(context+52,2);
    baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=context;c.r[6].w[0]=object_address;c.r[7].w[0]=consumed;c.r[8].w[0]=1;call_native(c,0x133128);
    check(ld32(context+16)==42 && ld32(context+48)==7 && ld32(context+52)==2 && ld32(consumed)==4,"native SP20 fixed-unit/count semantics");
    native_input_prompt_checks(c);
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
    ui::observe(c,0x132cd8);check(c.r[15].w[0]==352,"UI double-wrote core derived metric");
    at1_text::metric_advance(c,0x132cd8);check(c.r[15].w[0]==at1_text::slots[0].advances[0],"core derived metric was lost");
    c.r[17].w[0]=copy_slot;
    bool active_revoke=false;try{ui::observe(c,0x13f2e8);}catch(const std::runtime_error &e){active_revoke=std::string(e.what()).find("reuse active UI")!=std::string::npos;}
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
        const auto original_register=c.r[16].w[0];ui::observe(c,0x13f2e8);
        check(!ui::state.copies[0].generation && c.r[16].w[0]==original_register,"copied UI identity/frame/geometry refusal mutated caller");
    }
    post_copy();ui::state.mode=Mode::observe_only;auto copy_cpu=c;
    const auto old_n=ld8(copy_object+30);ui::observe(c,0x13f2e8);
    check(!std::memcmp(&copy_cpu,&c,sizeof c) && ld8(copy_object+30)==old_n && !ui::state.copies[0].generation,"copied UI observe-only mutated native state");
    ui::state.mode=Mode::present;
    // The traced first warning requires the parent's INTERNAL UI grammar v4:
    // keep every SP/IM token, use the original native copy and measure the
    // resulting derived layout. Wire StoryV3 remains a separate closed domain.
    auto &checking=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.source==0xa40a58;});
    prepare_popup(checking.source,copy_slot);const auto first_refusals=ui::stats.refusals,first_measure=ui::stats.measurements;run_popup();
    check(ui::stats.refusals==first_refusals && ui::stats.measurements==first_measure+1 && ui::state.copies[0].generation && ld32(copy_object)!=copy_slot+244 && equal_guest(copy_slot+244,checking.original),"first copied UI warning did not preserve/measure IM/SP through internal UI planner");
    const auto &planned=at1_text::slots[0].layout;std::size_t protected_at=0;
    for(const auto &control:checking.controls){
        auto found=std::search(planned.begin()+protected_at,planned.end(),control.begin(),control.end());
        check(found!=planned.end(),"first copied UI planner removed/reordered protected controls");protected_at=std::size_t(found-planned.begin())+control.size();
    }
    std::cout<<"COPIED_UI native_slots=5 generation_renewal=PASS measure_draw=PASS no_double_metric=PASS revocation=PASS refusal_controls=6 mode_inert=PASS first_warning_IM_SP_measure=PASS late_external_publication=PASS\n";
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
    std::size_t at=0;for(auto &t:ui::state.targets)if(!t.external){check(equal_guest(t.source,t.original),"source ELF C-string was written");at+=t.original.size();}
    check(at==originals.size(),"source totals");
    ui::report();std::cout<<"PASS admitted=264 measured="<<measured<<" drawn_cache_hit="<<drawn<<" packet_bytes="<<draw_packets<<" menu_labels=14 name_selector=8 IM_measure=6; controlled font/cache/heap, NOT game/GDI/GS\n";
#endif
    return 0;
} catch(const std::exception &e){std::cerr<<"UI FAIL: "<<e.what()<<"\n";return 1;}}
