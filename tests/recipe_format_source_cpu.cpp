// Exact formatter and resolver AOT; controlled RAM, no game/GS.
#include "units.hpp"
#include "../native/at1_text_overlay.cpp"
#include "fixtures/native_text_events.hpp"
#include "ui/text/internal.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>

#include "fixtures/ee_ram_only.hpp"
namespace ps2 {

void bad_entry(Cpu &,std::uint32_t pc) {throw std::runtime_error("bad entry "+std::to_string(pc));}
void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth) {call(c,c.pc,depth);}
void call(Cpu &c,std::uint32_t target,std::uint32_t depth) {
    if(target==0x1750000 && c.r[31].w[0]==0x13cd18) {c.r[2].w[0]=0;c.pc=c.r[31].w[0];return;}
    if(target==0x315b3c || target==0x315968) {gen::unit_0085(c,gen::entries_0085[(target-0x314000)/4],depth);return;}
    if(target>=0x3d0000&&target<0x3d4000) {gen::unit_00B4(c,gen::entries_00B4[(target-0x3d0000)/4],depth);return;}
    if(target>=0x3d4000&&target<0x3d8000) {gen::unit_00B5(c,gen::entries_00B5[(target-0x3d4000)/4],depth);return;}
    if(target>=0x3d8000&&target<0x3dc000) {gen::unit_00B6(c,gen::entries_00B6[(target-0x3d8000)/4],depth);return;}
    if(target>=0x3dc000&&target<0x3e0000) {gen::unit_00B7(c,gen::entries_00B7[(target-0x3dc000)/4],depth);return;}
    throw std::runtime_error("omitted indirect call "+std::to_string(target));
}
void breakpoint(Cpu &,std::uint32_t) {throw std::runtime_error("unexpected breakpoint");}
bool preempt(Cpu &) {throw std::runtime_error("unexpected preemption");}
}
namespace gen {
void unit_0001(ps2::Cpu &c,unsigned entry,unsigned) { // controlled scheduler tick, not a recipe operation
    if(entry!=391)throw std::runtime_error("unexpected scheduler entry");
    c.pc=c.r[31].w[0];
}
void unit_0009(ps2::Cpu &c,unsigned entry,unsigned) { // speaker portrait lookup, unrelated to text
    if(entry!=95)throw std::runtime_error("unexpected portrait entry");
    ps2::set32(c.r[2],0);c.pc=c.r[31].w[0];
}
}
using namespace ps2;
namespace text = ps2::at1_text;
namespace ui = ps2::at1_ui_text;
constexpr unsigned owner=0x1900000, stack=0x1e00000, dst=owner+0x2f5aa, popup=0xc3fb98, ctrl=0x1750000;
constexpr unsigned result_dst=owner+0x2f52a;
void check(bool ok,const char *why) {if(!ok) throw std::runtime_error(why);}
std::string stock_copy;
std::string drawn;
unsigned publication=0;
enum class Drift {none, wrong_frame, copied_byte, operand_byte, skip_copy};
Drift drift=Drift::none;
std::string bounded(unsigned address,unsigned capacity) {
    if(address>=kRamSize||capacity>kRamSize-address)return {};
    const auto *start=reinterpret_cast<const char*>(g_ram+address);
    const auto *end=std::find(start,start+capacity,'\0');
    return end==start+capacity?std::string{}:std::string(start,end);
}
namespace ps2::kernel {
bool allocate_text_blob(Cpu &,std::uint32_t pc,std::uint32_t size,
                        std::span<const TextProtectedSpan>,std::uint32_t &base,std::string &) {
    check(pc==0x13f2e8&&size&&!(size&15),"controlled layout allocator ABI");base=0xe00000;return true;
}
}
void prepare_popup(Cpu &c) {
    const auto sp=c.r[29].w[0];
    const bool speaker=ld64(sp+104)==0x13f4ac && ld64(sp+128)==0x13f4d4 && ld64(sp+144)==0x315994;
    check(speaker ? c.r[16].w[0]==ld16(owner+0x2eb50) : c.r[16].w[0]==6&&((ld64(sp+104)==0x13f3d8 &&
          ((ld64(sp+112)==0x314544 && ld64(sp+40)==owner) ||
           (ld64(sp+112)==0x315b7c && ld64(sp+136)==0x13cca4 && ld64(sp+128)==owner))) ||
          (ld64(sp+104)==0x13f4ac && ld64(sp+128)==0x13f4f8 && ld64(sp+144)==0x315834)),
          "real wrappers and type-6 prologue establish the copy owner frame");
    // Outside the witness: stock dialogue slot selection and style construction.
    // No hardcoded translation or layout: the real core planner runs below.
    const auto o=popup+64;
    c.r[17].w[0]=popup;
    st16(popup,6);st32(o+4,0);st16(o+22,352);st16(o+24,368);st16(o+26,0);st16(o+28,16);st8(o+30,13);
    st16(o+174,100);st16(o+176,100);
}
void post_copy(Cpu &c) {
    check(c.pc==0x13f2e8&&c.r[2].w[0]==popup+244&&c.r[16].w[0]==popup+244,"stock strcpy ABI");
    stock_copy=bounded(popup+244,234);
    const auto sp=c.r[29].w[0];
    const auto saved_caller=ld64(sp+112);
    const auto frame_slot=ld64(sp+128)==0x13f4d4?208u:
        c.r[30].w[0]==result_dst?(ld64(sp+104)==0x13f4ac?144u:176u):112u;
    const auto correct_frame=ld64(sp+frame_slot);
    if(drift==Drift::wrong_frame)st64(sp+frame_slot,0x3145ec);
    if(drift==Drift::copied_byte)st8(popup+244,ld8(popup+244)^1);
    const auto id=ld16(owner+0x2f08a);
    const auto source=ld32(0x70f088+(id-119)*64);
    if(drift==Drift::operand_byte)st8(source,ld8(source)^1);
    const auto before=c;
    if(drift!=Drift::skip_copy)check(!ps2::text_fixture::text_event(c,0x13f2e8),"normal post-copy hook must fall through");
    if(c.r[16].w[0]!=before.r[16].w[0]) {
        publication=c.r[16].w[0];
        check(bounded(popup+244,234)==stock_copy,"derive, never rewrite stock copy");
        auto expected=before;expected.r[16].sd[0]=publication;
        check(!std::memcmp(&expected,&c,sizeof c),"derived r16-only CPU effect");
    } else check(!std::memcmp(&before,&c,sizeof c),"rejected seam changed registers");
    st64(sp+112,saved_caller);
    st64(sp+frame_slot,correct_frame);
    if(drift==Drift::operand_byte)st8(source,ld8(source)^1);
    st32(popup+64,c.r[16].w[0]); // actual next instruction; leave measure/render outside the fixture
}
void capture_draw_bytes(Cpu &c) {
    check(c.r[31].w[0]==0x132378,"stock widget→draw→font handoff");
    drawn=bounded(c.r[4].w[0],512);
    if(!ui::detail::state.composed_saved.empty()) {
        const auto widget=c.r[21].w[0],object=c.r[16].w[0],plate=widget-48;
        const auto cell=ld16(object+22);
        const auto count=unsigned(drawn.size()/2);
        // Every injected glyph advances half a cell in this fixture.
        const int left=int(ld32(object+8))-int(count*cell/2);
        const int right=left+(count-1)*(cell/2)+cell;
        const int edge=ld16(plate+4)*16;
        check(left>=edge && right<=edge+284*16 && ld16(object+24)==18*16,
              "crafting heading exceeded the plate or changed font height");
    }
    c.pc=c.r[31].w[0];
}
#include "recipe_exact_slices.inc"

std::string at(unsigned address) {return reinterpret_cast<const char*>(g_ram+address);}
std::string expand(std::string format,std::span<const std::string> args) {
    std::string result;
    for(const auto &arg:args) {
        auto i=format.find('%');check(i!=std::string::npos&&format[i+1]=='s',"one ordered conversion per slot");
        result.append(format,0,i);result+=arg;format.erase(0,i+2);
    }
    check(format.find('%')==std::string::npos,"no extra conversion");
    return result+format;
}
std::string_view target_for(unsigned source) {
    switch(source) {
    case 0x9bde70:return reinterpret_cast<const char*>(target_9bde70);
    case 0x9be878:return reinterpret_cast<const char*>(target_9be878);
    case 0x9bfb40:return reinterpret_cast<const char*>(target_9bfb40);
    case 0x9bf130:return reinterpret_cast<const char*>(target_9bf130);
    case 0x9bfc78:return reinterpret_cast<const char*>(target_9bfc78);
    default:return {};
    }
}
Cpu cold() {Cpu c{};c.budget=1000000;c.r[29].w[0]=stack;c.r[28].w[0]=0xa7ea70;return c;}
int main(int argc,char **argv) {try {
    check(argc==3,"ELF and witness package paths");
    std::ifstream file(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()==9974324,"retail ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,0x97b764-0x1000);
    st8(0xc40504,1); // initialized dialog subsystem: skip unrelated audio bootstrap
    text::config.mode=text::Mode::present;text::config.proportional=true;text::config.virtual_ascii=true;
    text::config.font.assign(g_ram+0x644ef0,g_ram+0x644ef0+4558);
    text::config.blob.resize(32);text::config.targets.emplace_back();
    for(auto &m:text::config.metrics)m={10,11};text::config.metrics[66]={5,0};text::config.blank={5,0};
    text::attempted=true;std::string why;
    if(!ui::configure(argv[2],elf,text::Mode::present,{},why))throw std::runtime_error(why);
    ui::detail::state.proportional=true; // Supply synthetic Core metrics on Linux.
    for(auto ch:ui::detail::state.glyphs)
        ui::detail::state.metrics.emplace_back(text::translated_glyph_cp932(ch),text::NativeGlyphMetrics{12,12});
    std::ranges::sort(ui::detail::state.metrics,{},&decltype(ui::detail::state.metrics)::value_type::first);
    for(unsigned id:{119u,133u,163u}) {
        const auto name=ld32(0x70f088+(id-119)*64);
        auto c=cold();c.r[17].w[0]=owner;c.r[15].w[0]=0x20000;
        st16(owner+0x2f08a,static_cast<std::uint16_t>(id));st8(owner+0x2f525,1);
        std::fill_n(g_ram+dst,128,0xa5);
        publication=0;gen::recipe_announce(c,0);
        const auto expected=expand(at(0xa5fa50),std::array{at(name)});
        check(c.r[29].w[0]==stack&&at(dst)==expected&&stock_copy==expected,"JP resolver→sprintf→copy output");
        check(c.r[2].w[0]==popup+244,"stock copy return ABI survived the parent unwinds");
        check(ld8(dst+static_cast<unsigned>(expected.size())+1)==0xa5,"formatter boundary sentinel");
        check(publication,"controlled font derived layout");
        if(publication) {
            const auto layout=bounded(publication,4096);
            check(layout.find(target_for(name))!=std::string::npos&&layout.find(at(name))==std::string::npos,
                  "real planner did not publish the exact translated operand");
            check(layout.find("CR")!=std::string::npos,"explicit line breaks disappeared");
        }
        auto direct=cold();direct.r[2].w[0]=name;direct.r[16].w[0]=owner+0x2f068;
        direct.r[17].w[0]=owner+0x28000;direct.r[21].w[0]=owner;
        gen::recipe_direct(direct,0);
        check(ld32(owner+0x2f06c)==name,"direct Recipe path must publish the exact original pointer");
    }
    for(auto test:{Drift::wrong_frame,Drift::copied_byte,Drift::operand_byte}) {
        auto stale=cold();stale.r[17].w[0]=owner;stale.r[15].w[0]=0x20000;
        drift=test;publication=0;gen::recipe_announce(stale,0);
        check(!publication,"frame/copy/source drift published layout");
    }
    drift=Drift::none;
    auto c=cold();c.r[17].w[0]=owner;c.r[15].w[0]=0x20000;st8(owner+0x2f525,0);st8(dst,0xa5);
    publication=0;gen::recipe_announce(c,0);
    check(stock_copy==at(0xa5fa40)&&ld8(dst)==0xa5,"unformatted JP sibling bypasses sprintf");
    check(publication&&at(publication)==reinterpret_cast<const char*>(target_a5fa40),"ordinary fallback follows existing UI copy route");

    const std::string quality=at(0xa5f950), qty="\x81\x5b\x82\x50\x82\x51\x82\x57", sale="\x81\x5b\x82\x52\x82\x50\x82\x51";

    for(bool alternate:{false,true})for(unsigned branch=0;branch<3;++branch) {
        const unsigned mode=alternate?10:11,id=alternate?119:133;
        const auto name=ld32(0x70f088+(id-119)*64);
        st16(owner+0x2f08a,id);st8(0xd26fb0+3*id,128);st8(0xd26fb0+3*id+1,86);st8(0xd26fb0+3*id+2,0);
        st32(owner+8,owner);st16(owner,7);st32(owner+1032,0);st32(owner+28,mode);
        auto init=cold();init.r[4].w[0]=owner;init.r[5].w[0]=0x315b3c;init.r[6].w[0]=ctrl;
        gen::unit_000F(init,123,0);
        check(ld32(owner+32+mode*4)==0x315b3c&&ld32(owner+432+mode*4)==ctrl,"real modal registration stores both callbacks");
        for(auto control:{Drift::none,Drift::wrong_frame,Drift::copied_byte,Drift::operand_byte,Drift::skip_copy}) {
            auto result=cold();result.r[20].w[0]=owner;result.r[17].w[0]=owner+0x28000;
            result.r[19].w[0]=0xd26fb0;result.r[22].w[0]=branch==2?2:0;result.r[21].w[0]=branch==1?0:1;
            std::fill_n(g_ram+result_dst,128,0xa5);publication=0;drift=control;
            if(alternate)gen::recipe_mix119(result,0);else gen::recipe_mix(result,0);
            const auto format=std::array{0xa5faf8u,0xa5fb38u,0xa5fb88u}[branch];
            const std::array jp{sale,quality,at(name),qty};
            const auto expected=expand(at(format),std::span(jp).subspan(branch?0:1));
            check(at(result_dst)==expected&&stock_copy==expected&&result.r[29].w[0]==stack,
                  "real numeric writers→retail formatter→actual modal copy, exact stock bytes and SP");
            check(ld8(result_dst+expected.size()+1)==0xa5,"multi stock formatter wrote beyond its terminator");
            check(bool(publication)==(control==Drift::none),"multi publication/rejection");
            check(!ui::detail::state.recipe.owner,"multi consumer or producer return retired handoff");
            if(publication) {
                const auto layout=at(publication);
                check(layout.find(target_for(name))!=std::string::npos && layout.find(at(name))==std::string::npos &&
                      layout.find(quality)!=std::string::npos && layout.find(qty)!=std::string::npos &&
                      (!branch || layout.find(sale)!=std::string::npos),"translated exact name, stock quality/amount/qty");
                check(ld32(popup+64)==publication,"original publication stores the derived layout");
            }
            check(ld16(owner)==7&&ld32(owner+1032)==0,"real modal callback unwound to previous state");
        }
    }
    drift=Drift::none;

    // The two mode-10 producers retain neither the item-name pointer nor
    // the speaker table row in the copy ABI. Exercise all eight formats.
    for(unsigned row=0;row<4;++row)for(bool made:{false,true}) {
        const unsigned id=119,name=ld32(0x70f088),format=ld32(0x8bbfa8+row*36+(made?28:0));
        st16(owner+0x2f08a,id);st8(0xd26fb0+3*id+2,0);st16(owner+0x2f514,row-1);
        st16(owner+0x2eb50,row?1:6);st16(owner+0xe7c0+434,1);st16(owner+0xe7c0+128+156,12);
        st32(owner+8,owner);st16(owner,7);st32(owner+1032,0);st32(owner+28,10);
        auto init=cold();init.r[4].w[0]=owner;init.r[5].w[0]=0x315968;init.r[6].w[0]=ctrl;
        gen::unit_000F(init,123,0);
        for(auto control:{Drift::none,Drift::wrong_frame,Drift::copied_byte,Drift::operand_byte,Drift::skip_copy}) {
            auto result=cold();result.r[16].w[0]=0x20000;result.r[made?20:18].w[0]=owner;
            publication=0;drift=control;
            if(made)gen::recipe_made(result,0);else gen::recipe_missing(result,0);
            const std::string number="\x82\x50\x82\x51";
            const std::array args{at(name),number};
            check(stock_copy==expand(at(format),std::span(args).first(made?2:1)) && at(result_dst)==stock_copy &&
                  ld32(owner+0x2eb64)==result_dst,"speaker format, resolved item and quantity must stay original");
            check(bool(publication)==(control==Drift::none) && !ui::detail::state.recipe.owner,
                  "speaker recipe publication/refusal or retirement");
            if(publication)check(at(publication).find(target_for(name))!=std::string::npos &&
                                 (!made || at(publication).find(number)!=std::string::npos),"translated name or number missing");
        }
    }
    drift=Drift::none;
    std::cout<<"PASS four speakers: missing ingredients and result count through original mode-10 copy\n";

    // 2D8350 resolves the selected variant; it is not the card-name resolver.
    st16(owner+0x2eb50,6);
    st16(owner+0x2f08a,119);
    for(auto selector:{0u,2u}) {
        st16(owner+0x2f512,selector);
        auto rename=cold();rename.r[21].w[0]=owner;publication=0;
        gen::recipe_rename(rename,0);
        check(ld32(owner+0x2eb64)==result_dst && stock_copy==at(result_dst) && rename.r[29].w[0]==stack,
              "rename uses real descriptor store and modal copy");
        if(!selector) {
            check(publication && at(publication).find(target_for(0x9bde70))!=std::string::npos,
                  "rename translated its exact resolved base name");
        } else {
            check(!publication && stock_copy!=expand(at(0xa5fbd8),std::array{at(0x9bde70)}),
                  "untranslated selected variant must not use translated base card name");
        }
        check(!ui::detail::state.recipe.owner,"rename handoff retired");
    }

    // Actual producer store, type-16 descriptor builder and draw leaf; outer
    // widget/list frames and the device are controlled in this fixture.
    constexpr unsigned heading_obj=stack+656, heading_scratch=stack+1232;
    for(bool alternate:{false,true}) {
        auto title=cold();title.r[alternate?19:18].w[0]=owner;
        if(alternate)gen::recipe_title119(title,0);else gen::recipe_title(title,0);
        const auto jp=expand(at(0xa5fa78),std::array{at(0x9bde70)});
        const auto ru=expand(reinterpret_cast<const char*>(target_a5fa78),std::array{std::string(target_for(0x9bde70))});
        check(ld32(0x427e78)==result_dst && at(result_dst)==jp,"title stock formatter and exact shared publication");
        st64(stack+2216,0x1163f4);st64(stack+2256,0x11907c);st64(stack+2272,0x11e4e8);
        st64(stack+2288,owner+0x2ebcc);st64(stack+2304,0x11e430);st64(stack+2336,0x312d9c);
        auto draw=[&](const std::string &expected) {
            auto widget=cold();widget.r[21].w[0]=0x427e60;widget.r[23].w[0]=ctrl;
            std::fill_n(g_ram+heading_scratch,512,0xa5);
            gen::recipe_widget(widget,0,0);
            check(drawn==expected && widget.pc==0x117640,"type-16 passes exact bytes to stock draw");
            check(ld32(heading_obj)==result_dst && ld32(0x427e78)==result_dst && widget.r[29].w[0]==stack &&
                  std::all_of(g_ram+heading_scratch,g_ram+heading_scratch+512,[](auto b){return b==0xa5;}),
                  "title draw restored object pointer, borrowed bytes and ABI");
        };
        draw(ru);
        st64(stack+2288,owner+0x2ebd0);draw(jp);st64(stack+2288,owner+0x2ebcc);
        auto close=cold();close.r[16].w[0]=owner;
        check(!ui::observe(close,alternate?0x316a90:0x314a58),"title close stays stock");
        draw(jp);
    }

    // Capture from the pinned formatter/store instructions and exercise the
    // existing type-16 builder and native draw with controlled outer frames.
    struct CraftHeading {
        void (*produce)(Cpu &,unsigned);
        unsigned source_offset,format,widget,draw_return;
        const unsigned char *target;
    };
    for(const auto &route:std::array<CraftHeading,3>{{
        {gen::recipe_craft_0,86,0xa5fee8,0x4275f0,0x31ecf8,target_a5fee8},
        {gen::recipe_craft_1,1100,0xa5fef8,0x426d50,0x31f6fc,target_a5fef8},
        {gen::recipe_craft_2,436,0xa5ff18,0x427f20,0x31fdf4,target_a5ff18},
    }})for(const auto name:{0x9bde70u,0x9bf130u,0x9bfc78u}) {
        const auto source=owner+route.source_offset;
        const auto jp=expand(at(route.format),std::array{at(name)});
        const auto ru=expand(reinterpret_cast<const char*>(route.target),
                             std::array{std::string(target_for(name))});
        auto produce=[&]() {
            auto cpu=cold();cpu.r[16].w[0]=0x420000;cpu.r[18].w[0]=owner;
            cpu.r[29].w[0]=stack+2288;cpu.r[2].w[0]=name;
            route.produce(cpu,0);
            check(ld32(route.widget+24)==source && at(source)==jp &&
                  cpu.r[2].w[0]==jp.size(),"crafting stock formatter return, bytes and descriptor");
            // Install the later widget/list frames after the formatter returns.
            st64(stack+2216,0x1163f4);st64(stack+2240,owner);
            st64(stack+2256,0x11907c);st64(stack+2272,route.draw_return);
        };
        auto draw=[&](const std::string &expected) {
            auto cpu=cold();cpu.r[21].w[0]=route.widget;cpu.r[23].w[0]=ctrl;
            std::fill_n(g_ram+heading_scratch,512,0xa5);
            const auto original=at(source);
            gen::recipe_widget(cpu,0,0);
            check(drawn==expected && cpu.pc==0x117640,"crafting exact draw bytes");
            check(ld32(heading_obj)==source && ld32(route.widget+24)==source &&
                  at(source)==original && cpu.r[29].w[0]==stack &&
                  std::all_of(g_ram+heading_scratch,g_ram+heading_scratch+512,[](auto b){return b==0xa5;}),
                  "crafting draw restored stock string, object, widget and scratch");
        };
        produce();draw(ru);draw(jp);
        produce();st64(stack+2240,owner+4);draw(jp);st64(stack+2240,owner);
        auto retired=cold();retired.r[18].w[0]=owner;retired.r[29].w[0]=stack+2288;
        check(!ui::observe(retired,route.draw_return),"crafting return hook stays stock");
        draw(jp);
        produce();st8(source,ld8(source)^1);draw(at(source));
        produce();st64(stack+2272,route.draw_return+8);draw(jp);
        check(!ui::observe(retired,route.draw_return),"crafting unconsumed witness retires");
    }
    std::cout<<"PASS three crafting type-16 heads: stock format, exact RU, restored scratch, frame/source refusals and draw-return retirement\n";

    const std::array<std::string,4> args{"100", "S", at(ld32(0x70f088)), "5"};
    for(unsigned i=0;i<args.size();++i) std::strcpy(reinterpret_cast<char*>(g_ram+ctrl+i*64),args[i].c_str());
    for(auto [format,n,ret]: {std::array{0xa5fa78u,1u,0x3145ecu},std::array{0xa5fbd8u,1u,0x315818u},
                              std::array{0xa5faf8u,3u,0x31505cu},std::array{0xa5fb38u,4u,0x31511cu},
                              std::array{0xa5fb88u,4u,0x3171e8u}}) {
        auto call=cold();call.r[4].w[0]=ctrl+512;call.r[5].w[0]=format;call.r[31].w[0]=ret;
        for(unsigned i=0;i<n;++i) call.r[6+i].w[0]=ctrl+i*64;
        gen::unit_00B5(call,225,0);
        auto expected=expand(at(format),std::span(args).first(n));
        check(at(ctrl+512)==expected&&call.pc==ret&&call.r[2].w[0]==expected.size(),"other sprintf ABI/output");
    }
    std::cout<<"PASS original retail Recipe producer (3 Items), JP direct/fallback, actual copy, and 5 other sprintf formats (1/3/4 args)\n"
             <<"PASS production Recipe observer: 3 formatted RU layouts, ordinary RU fallback, wrong frame and source/copy drift rejected (controlled geometry/metrics)\n"
             <<"PASS Recipe 3/4-slot (six actual modal producer paths): exact stock numeric/quality bytes, RU item, four refusal/retirement controls each\n"
             <<"PASS standalone Recipe: modal selected variant/base and two title producers→type-16→stock draw handoff, scoped restoration and retirement\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
