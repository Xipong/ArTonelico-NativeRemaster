#define main unused_ui_fixture_main
#define UI_TEST_DIALOGUE_ADMISSION
#include "../native_ui_text_test.cpp"
#undef main
#include "units.hpp"
#include "ui/text/help_art.hpp"
#include "ipu/ipu.hpp"
#include <bit>
#include <set>

namespace help_ipu_fixture {
std::function<void()> scheduled;
std::vector<std::uint8_t> rgb;
}

// Programmed input FIFO and a recording DMA sink. No video decoder test
// override; the production scheduler callback runs after the IDEC command.
namespace ps2 {
std::uint64_t frames_run() {return 0;}
std::uint64_t now() {return 0;}
std::uint64_t scheduled_at(int) {return help_ipu_fixture::scheduled?1:UINT64_MAX;}
void schedule(int,std::uint64_t,std::function<void()> fn) {
    check(!help_ipu_fixture::scheduled,"unexpected second IDEC callback");
    help_ipu_fixture::scheduled=std::move(fn);
}
namespace dmac {
std::span<const std::uint8_t> ipu_pull(std::size_t) {return {};}
std::size_t ipu_push_many(const std::uint8_t *p,std::size_t count) {
    auto &dst=help_ipu_fixture::rgb;
    dst.insert(dst.end(),p,p+16*count);
    return count;
}
}
namespace hw {
void intc_raise(unsigned cause) {check(cause==8,"unexpected IPU interrupt");}
}
}

namespace {
constexpr unsigned end=0x1fff000, owner=0x1900000, inputs=0x1901000, widget=0x4a4788;
constexpr unsigned copy_slot=0xc3fb98, text=copy_slot+64, heap=0xe00000;
bool recording{};
bool song_geometry{};
unsigned song_cell{};
unsigned song_rows{};
std::array<ui::Bytes,2> song_text;
unsigned magic_limit{};
std::vector<unsigned> drawn;

std::vector<unsigned> glyphs(std::span<const std::uint8_t> characters) {
    std::vector<unsigned> pairs;
    for (std::size_t i=0;i+1<characters.size();i+=2)
        pairs.push_back(256u*characters[i]+characters[i+1]);
    return pairs;
}

void run(Cpu &c,unsigned entry,unsigned stop=end,unsigned caller=0) {
    c.pc=entry;c.r[31].w[0]=caller?caller:stop;
    for (unsigned turns=0;c.pc!=stop && turns<200;++turns) {
        c.pc&=~kUnwind;
        ps2::dispatch(c,0,0);
    }
    check(c.pc==stop,"retail EE slice did not reach its continuation");
}

void cache(std::span<const std::uint8_t> characters,std::span<const std::uint8_t> original={}) {
    ui::Target fixture;
    for (const auto line:{characters,original})
        for (const auto pair:glyphs(line)) {
            fixture.ordinary.push_back(unsigned(fixture.target.size()));
            fixture.target.insert(fixture.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        }
    prepare_cache(fixture);drawn.clear();
}

ui::Bytes visible_reward(const ui::Bytes &bytes) {
    ui::Bytes result;
    for(unsigned i=0;i+1<bytes.size();) {
        if(bytes[i]>=128 || (bytes[i]=='C' && bytes[i+1]=='R')) {
            const auto pair=256u*bytes[i]+bytes[i+1];
            if(pair!=0x4352 && pair!=translated_glyph_cp932(U' '))
                result.insert(result.end(),{bytes[i],bytes[i+1]});
            i+=2;
        } else result.push_back(bytes[i++]);
    }
    return result;
}

void other_pickup(unsigned pc,bool russian,unsigned topic_id=0) {
    constexpr unsigned stack=0x1800000;
    const bool topic=pc==0x1beaac;
    const auto source=stack+(topic?176:0),row=0x7361b0+28*topic_id;
    Cpu c;baseline(c);c.r[4].w[0]=text;
    run(c,0x131a8c);
    st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
    if(!topic) {
        baseline(c);c.r[4].w[0]=stack+256;c.r[5].w[0]=226;
        run(c,0x2d92cc,0x2db0b0);
    }
    // Supply the caller frame at the end of the JAL delay slot. Execute
    // retail sprintf, then the popup wrapper and its original copy path.
    baseline(c);c.r[31].w[0]=pc+8;c.r[4].w[0]=source;c.r[15].w[0]=row;
    c.r[5].w[0]=topic?0xa105d8:0xa3c700;
    c.r[6].w[0]=topic?ld32(0x6f2028+4*ld16(row)):stack+256;
    c.r[7].w[0]=topic?ld32(row+24):0;
    check(!ps2::at1_ui_text::observe(c,pc),"formatter intercepted");
    run(c,0x3d6918,pc+8);
    const ui::Bytes jp(g_ram+source,g_ram+source+std::strlen(reinterpret_cast<char*>(g_ram+source))+1);
    if(russian)check(ui::state.pickup.ready && ui::state.pickup.jp==jp,"formatter evidence");
    baseline(c);
    if(topic) {
        c.r[29].w[0]-=32;c.r[16].w[0]=source;
        st64(stack-8,0x1beb1c);
        run(c,0x19bff8,0x13f2f4);
    } else {
        c.r[4].w[0]=source;
        run(c,0x13f3c0,0x13f2f4,0x2db10c);
    }
    check(ui::equal(source,jp) && ui::equal(copy_slot+244,jp),"reward bytes changed");
    check((ld32(text)!=copy_slot+244)==russian && !ui::state.pickup.cpu,"reward language");
}

struct FieldCaller { unsigned resume,offset,success,failure; };
constexpr FieldCaller callers[]={
    {0x1be990,32,0x1be9dc,0x1be9a0}, {0x1bebf8,304,0x1bed8c,0x1bec08},
    {0x1c08d4,464,0x1c0910,0x1c08e4}, {0x1c8f3c,32,0x1c8f88,0x1c8f4c},
    {0x1c9068,32,0x1c909c,0x1c909c},
};
void field_pickup(unsigned item,unsigned count,bool full,bool russian,
                  FieldCaller caller=callers[0],bool stale=false) {
    constexpr unsigned stack=0x1800000,inventory=0xd26fb0;
    const auto source=stack+caller.offset;
    Cpu c;baseline(c);c.r[4].w[0]=text;
    run(c,0x131a8c);
    st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
    if(item<925) {
        st8(inventory+item*3,full?99:0);
        st8(inventory+item*3+2,0);
    }
    baseline(c);c.r[4].w[0]=item;c.r[5].w[0]=count;c.r[6].w[0]=source;
    run(c,0x19be8c,item==925?0x19bf0c:caller.resume,caller.resume);
    if(item<925)check(c.r[2].w[0]==!full && ld8(inventory+item*3)==(full?99:0),"pickup result drift");
    const auto &pending=ui::state.pickup;
    if(russian && (!pending.ready || !ui::equal(source,pending.jp)))
        throw std::runtime_error("pickup capture "+std::to_string(item));
    const auto expected=pending.ru, badge=pending.badge;
    if(russian && item==925) {
        ui::Bytes digits;
        for(char d:std::to_string(count))digits.insert(digits.end(),{0x82,std::uint8_t(0x4f+d-'0')});
        check(std::search(expected.begin(),expected.end(),digits.begin(),digits.end())!=expected.end(),
              "pickup lost fullwidth Leaf amount");
    }
    if(russian && item>=226 && item<566)check(badge.size()==4,"lost crystal badge");
    if(russian && item<925) {
        const auto &name=ui::state.targets.at(ui::find_source(pending.name)).target;
        ui::Bytes operand=badge;
        operand.insert(operand.end(),name.begin(),name.end()-1);
        check(std::search(expected.begin(),expected.end(),operand.begin(),operand.end())!=expected.end(),
              "translated item or badge missing");
    }
    if(stale)st8(source+3,'F'); // invalidate the captured crystal badge
    const ui::Bytes original(g_ram+source,g_ram+source+std::strlen(reinterpret_cast<char*>(g_ram+source))+1);
    baseline(c);c.r[29].w[0]-=32;c.r[16].w[0]=source;
    st64(stack-8,full?caller.failure:caller.success);
    run(c,0x19bff8,0x13f2f4);
    check(ui::equal(source,original) && ui::equal(copy_slot+244,original),"changed pickup bytes");
    if(!russian || stale) {
        check(ld32(text)==copy_slot+244 && !ui::state.pickup.cpu,"JP pickup replaced");return;
    }
    const auto &layout=ps2::at1_text::slots[0].layout;
    check(ld32(text)!=copy_slot+244 && !ui::state.pickup.cpu,"pickup not consumed");
    check(visible_reward(layout)==visible_reward(expected),"pickup changed name, count or controls");
}

void rewards() {
    const auto row=owner+96,name=row+12;
    // The first 146 retail enemy rows have localized names. Exercise the
    // full A–D suffix set even on the widest one, plus the single-enemy form.
    for (unsigned enemy=0;enemy<146;++enemy) for (int variant=-1;variant<=3;++variant) {
        const auto source=ld32(0x6f2620+enemy*64);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        auto original=entry.original, translated=entry.target;
        if (variant>=0) for (auto *line:{&original,&translated})
            line->insert(line->end()-1,{0x82,std::uint8_t(0x60+variant)});
        st16(inputs,enemy);st16(inputs+4,std::uint16_t(variant));
        Cpu c;baseline(c);
        c.r[4].w[0]=owner;c.r[5].w[0]=1;c.r[6].w[0]=inputs;c.r[7].w[0]=inputs+4;
        c.r[8].sd[0]=-1; // no reward items, same enemy-name formatter
        run(c,0x323ab4);
        check(ui::equal(name,original),"unexpected bytes from the original reward formatter");
        for (const auto russian:{true,false}) {
            ui::state.mode=russian?Mode::present:Mode::observe_only;
            const auto &expected=russian?translated:original;
            cache(translated,original);baseline(c);
            c.r[19].w[0]=owner;c.r[22].w[0]=0;c.r[23].w[0]=packet_context;
            st32(owner+52,(1728+60)*16);st32(owner+56,(1824+78)*16);st8(0xc265dc,128);
            recording=true;
            run(c,0x323cd8,0x323e8c);
            recording=false;
            check(drawn==glyphs(expected) && ld32(packet_context)>packets,
                  "reward glyph packets used the wrong name or suffix");
            check(ld32(widget+24)==name && ui::equal(name,original) && ui::state.scopes.empty(),
                  "reward text scope changed the canonical row or descriptor");
        }
    }
}

void choice_rows() {
    ui::state.mode=Mode::present;
    using namespace menu_draw_fixture;
    constexpr unsigned table=0x417c30,caption=table+3*48,list=owner+1048,commands=list+1080;
    st32(list,table);st32(list+12,2);st32(list+16,1);st32(list+20,0);st32(list+24,commands);
    st8(0xc265dc,96);
    native::install(submit,nullptr);
    ui::label_font=raster;
    // Distinct shop producers use separate Buy/Sell C-strings for this widget.
    for(const auto labels:{0xa3c800u,0xa3eb38u})for(unsigned row=0;row<2;++row) {
        const auto source=ld32(labels+4*row);
        const auto command=commands+8*row;
        st32(command,0x00030003);st32(command+4,source);
        st32(caption+24,source);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        for(bool stale:{false,true}) {
            if(stale)st32(command+4,ld32(labels+4*(1-row)));
            const auto before=draws;
            rasterized.clear();
            cache(entry.target);
            Cpu c;baseline(c);
            c.r[16].w[0]=list;c.r[17].w[0]=row;
            c.r[4].w[0]=packet_context;c.r[5].w[0]=table;
            c.r[6].w[0]=400;c.r[7].w[0]=224+25*row;
            recording=true;
            run(c,0x119060,0x2bedf4);
            recording=false;
            check(ld32(caption+24)==source && ui::state.scopes.empty(),"choice changed the widget");
            if(stale) {
                check(draws==before && !drawn.empty(),"stale choice accepted native ink");
                continue;
            }
            check(draws==before+1 && drawn.empty() && ld32(packet_context)==packets &&
                  rasterized==(row?U"Продать":U"Купить") && presented.raster_scale==4 &&
                  presented.x>=410 && presented.x+presented.width<=580 &&
                  presented.y>=224+25*row && presented.y+presented.height<=247+25*row,
                  "choice failed to use the native 4x label renderer within its own row");
        }
    }
    // The stock synthesis constructor expands the same three plates before
    // adding the three authored commands. Native text follows that width.
    st32(list+12,3);
    for(unsigned i=0;i<3;++i)st32(table+48*i+16,343);
    constexpr std::array<unsigned,3> sources{0xa5faa8,0xa5fac8,0xa5fae0};
    constexpr std::array<std::u32string_view,3> expected{U"Смешать старые и новые",U"Продать старые",U"Продать новые"};
    for(unsigned row=0;row<sources.size();++row) {
        const auto source=sources[row],command=commands+8*row;
        st32(command,0x00030003);st32(command+4,source);st32(caption+24,source);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        for(bool malformed:{false,true}) {
            if(malformed)st32(table+48+16,190);
            const auto before=draws;rasterized.clear();cache(entry.target);
            Cpu c;baseline(c);c.r[16].w[0]=list;c.r[17].w[0]=row;
            c.r[4].w[0]=packet_context;c.r[5].w[0]=table;
            c.r[6].w[0]=120;c.r[7].w[0]=224+25*row;
            recording=true;run(c,0x119060,0x2bedf4);recording=false;
            if(malformed)check(draws==before && !drawn.empty(),"incoherent plates accepted native choice");
            else check(draws==before+1 && drawn.empty() && rasterized==expected[row] &&
                       presented.x>=130 && presented.x+presented.width<=453 &&
                       presented.y>=224+25*row && presented.y+presented.height<=247+25*row,
                       "wide synthesis selector failed to fit native ink");
            check(ld32(caption+24)==source && ui::state.scopes.empty(),"synthesis choice altered source");
            st32(table+48+16,343);
        }
    }
    for(unsigned i=0;i<3;++i)st32(table+48*i+16,190);
    native::install(nullptr,nullptr);
}

void town_rows() {
    using namespace menu_draw_fixture;
    constexpr unsigned table=0x895570,shadow=table+2*48,face=table+3*48;
    constexpr unsigned list=owner+1036,commands=list+1080;
    st32(list,table);st32(list+4,413);st32(list+8,20);
    st32(list+12,5);st32(list+16,3);st32(list+20,0);st32(list+24,commands);
    st8(0xc265dc,96);
    static native::Canvas shadow_ink;
    native::install(+[](native::Canvas canvas) {
        if(canvas.visual_owner.object==shadow)shadow_ink=canvas;
        return submit(std::move(canvas));
    },nullptr);
    ui::label_font=raster;
    for(unsigned item=0;item<=24;++item) {
        const auto row=item==24?4:item%4,command=commands+24*row;
        const auto source=item==24?0xa398a8:ld32(0x895450+12*item);
        st32(command,0x00030002);st32(command+4,source);
        st32(command+8,0x00030003);st32(command+12,source);
        st32(command+16,0);st32(command+20,row==4);
        st32(shadow+24,source);st32(face+24,source);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        const auto before=draws;
        const auto draw_row=[&](Mode mode) {
            config.mode=ui::state.mode=mode;
            rasterized.clear();
            cache(entry.target,entry.original);
            Cpu c;baseline(c);
            c.r[16].w[0]=list;c.r[17].w[0]=row;
            c.r[4].w[0]=packet_context;c.r[5].w[0]=table;
            c.r[6].w[0]=413;c.r[7].w[0]=20+30*row;
            recording=true;
            run(c,0x119060,0x2bedf4);
            recording=false;
        };
        draw_row(Mode::observe_only);
        const auto original=glyphs(entry.original);
        auto both=original;
        both.insert(both.end(),original.begin(),original.end());
        // Each JP pass emits 128 bytes of setup, one UV/XYZ pair per
        // corner of each sprite, and 64 bytes restoring the GS state.
        const unsigned glyph_bytes=32*unsigned(original.size()),pass=128+glyph_bytes+64;
        check(draws==before && drawn==both && glyph_bytes && ld32(packet_context)==packets+2*pass,
              "town JP face/shadow no longer use the original glyph writer");
        const unsigned first=packets+pass+128;
        const auto a=::at1::ui_coordinates::source::gs_point(ld32(first+8));
        const auto b=::at1::ui_coordinates::source::gs_point(ld32(first+glyph_bytes-8));
        const int center=int((a.x+b.x)/2),mid=int((a.y+b.y)/2);
        check(center==413+95 && mid==20+30*int(row)+14 &&
              ld32(first-pass+8)==ld32(first+8)+0x00200020,
              "town JP text band or shadow displacement changed");
        draw_row(Mode::present);
        check(draws==before+2 && drawn.empty() && ld32(packet_context)==packets &&
              presented.raster_scale==4 && presented.x>=center-90 &&
              presented.x+int(presented.width)<=center+90 &&
              std::abs(2*(presented.x-center)+int(presented.width))<=1 &&
              presented.y>=mid-12 && presented.y+int(presented.height)<=mid+12 &&
              rasterized.size()==2*entry.ordinary.size(),
              "town title/shadow failed to fit the 200x30 plate");
        int left=10000,right=0,upper=10000,lower=0;
        const int stride=4*int(presented.width);
        for(int i=0;i<int(presented.rgba.size());++i)if(presented.rgba[i]>>24) {
            const int x=4*presented.x+i%stride,y=4*presented.y+i/stride;
            left=std::min(left,x);right=std::max(right,x+1);
            upper=std::min(upper,y);lower=std::max(lower,y+1);
        }
        check(std::abs(left+right-8*center)<=1 && std::abs(upper+lower-8*mid)<=1,
              "visible town ink shifted off the original JP text band");
        check(shadow_ink.visual_owner.part==row && presented.visual_owner.part==row &&
              shadow_ink.x==presented.x+2 && shadow_ink.y==presented.y+2 &&
              shadow_ink.width==presented.width && shadow_ink.height==presented.height &&
              std::abs(2*(presented.y-mid)+int(presented.height))<=1,
              "town face and shadow lost original type-16 anchor separation");
        if(item==1)check(rasterized.starts_with(U"Гостиница «Под башней»"),"town quotes lost");
    }
    native::install(nullptr,nullptr);
}

void shop_number_labels() {
    using namespace menu_draw_fixture;
    constexpr unsigned shop=0x1b00000;
    constexpr unsigned table=0x429510, wallet=0x417de0,total=0x428610;
    constexpr unsigned entry_pc=0x116588, number=0x40ce90;
    // The test executes the unmodified stock type-15 writer. Only the
    // established outer frames are supplied by the fixture.
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st32(0xc265dc,128);
    st32(shop+8,shop);
    for(unsigned surface=0;surface<3;++surface)
    for(const bool alt:{false,true})
    for(unsigned variant=0;variant<(surface==0?3u:1u);++variant) {
        if(alt && surface==1)continue; // both shops share the exact same wallet owner
        // Initial standard descriptors, populated buy list, populated sell list.
        if(alt && surface==0 && variant==0)continue;
        const bool sell=variant==2;
        const unsigned list=shop+(alt?7584:2224), quantity=shop+(alt?0x13480:73360);
        st32(shop+24,alt?0x2e1420:0x2dbba8);
        st32(list,table);st32(list+12,5);st32(list+16,6);st32(list+20,13);
        st32(list+28,13);st32(list+32,5);
        const int base=surface==2?285:16;
        const unsigned n=surface==0?15u:surface==1?1u:1u;
        for(unsigned j=0;j<n;++j) {
            const unsigned material=table+(6+(j/3)*13)*48;
            const auto descriptor=surface==1?wallet:surface==2?total:
                material+(j%3==0?5:j%3==1?7:10)*48;
            const bool suffix=surface||j%3==2;
            const bool price=sell && j%3==1;
            const auto peer=suffix?descriptor-48:descriptor+(price?2:1)*48;
            check(ld32(peer)==number,"changed retail Shop numeric fixture");
            for(unsigned value:{0u,42u,123u,12345u,12345678u}) {
                const auto stock=ld32(descriptor+24);
                const auto live=surface==2?0xa79a18u:j%3==0?0xa797b0u:j%3==1?0xa797b8u:0xa797c0u;
                const auto source=price?0xa3f188u:(alt || variant)?live:stock;
                st32(descriptor+24,source);
                const auto &text=ui::state.targets.at(ui::find_source(source));
                const auto pos=ld32(descriptor+4);
                const int peer_x=ld16(peer+4);
                const unsigned outer=surface==0?0x116480:0x1163f4;
                st32(peer+16,value);
                const auto digits=int(std::to_string(value).size());
                for(unsigned control=0;control<(price?5u:3u);++control) {
                    Cpu c;baseline(c);
                    c.r[4].w[0]=packet_context;c.r[5].w[0]=descriptor;
                    c.r[6].w[0]=(1728+base)*16;c.r[7].w[0]=(1824+19)*16;
                    const auto sp=c.r[29].w[0]-2224;
                    st64(sp+2232,surface==2?quantity:list);
                    st64(sp+2256,0x11907c);
                    st64(sp+2272,surface==2?0x309578:0x2bfe50);
                    st64(sp+2280,0x142658);st64(sp+2312,alt?0x2e163c:0x2dbce0);
                    st64(sp+2352,0x14278c);st64(sp+2384,0x2e62e4);
                    st64(sp+2400,sell?(alt?0x2e15bc:0x2dbc58):(alt?0x2e148c:0x2dbc14));
                    st16(shop,sell?(alt?16:10):surface==2?(alt?10:6):(alt?4:3));st16(shop+2,ld16(shop));
                    // A stale price pointer with a buy mode or visible stock
                    // count must never claim the wider space of a sale row.
                    st16(list+0x10bb0,sell && control!=3);
                    if(price)st16(descriptor+48+8,control==4?0:0xffff);
                    if(control==2) {
                        // Reject a foreign outer chain even with identical
                        // words, number descriptors, mode and coordinates.
                        st64(sp+(surface==0?2384:2272),0x2dbba8);
                    }
                    ui::state.mode=control==1?Mode::observe_only:Mode::present;
                    native::install(submit,nullptr);
                    ui::label_font=raster;
                    cache(text.target,text.original);
                    const auto before=draws;
                    rasterized.clear();
                    recording=true;run(c,entry_pc,outer);recording=false;
                    check(c.r[29].w[0]==sp+2224 && ld32(descriptor+4)==pos &&
                          ld32(descriptor+24)==source && ld32(peer+16)==value,
                          "Shop caption modified retail widget or number state");
                    if(control || (!suffix && !price && value>99)) {
                        check(draws==before && !drawn.empty(),"foreign/JP/impossible label changed");
                        continue;
                    }
                    check(draws==before+1 && drawn.empty() && ld32(packet_context)==packets &&
                          presented.raster_scale==4 && presented.height>=7,
                          "Shop caption did not make an owned one-pass draw");
                    const int min_x=base+ld16(descriptor+4),max_x=base+(surface==1?192:surface==2?286:289)-5;
                    const int ink_right=presented.x+int(presented.width);
                    check(presented.x>=min_x && ink_right<=max_x &&
                          (suffix?presented.x>=base+peer_x+4:ink_right<=base+peer_x-12*digits-4),
                          "Shop text touched a retail numeric cell");
                    check(presented.x>=0 && ink_right<=640 && ink_right>presented.x,
                          "Shop label left its source-space bounds");
                }
                st32(descriptor+24,stock);
            }
        }
    }
    ui::state.mode=Mode::present;
    native::install(nullptr,nullptr);
}

std::span<const std::uint8_t> decode_help_plate(const std::filesystem::path &asset) {
    namespace art=ps2::at1_save_phase_art;
    auto stream=ps2::at1_text::read_file(asset,512u<<10);
    check(stream.size()>32 && !std::memcmp(stream.data(),"ipum",4) &&
          art::u16(stream.data()+8)==art::width && art::u16(stream.data()+10)==art::height &&
          art::u32(stream.data()+12)==1,"not a retail Help still");
    constexpr unsigned command=0x10002000;
    auto &out=help_ipu_fixture::rgb;
    out.clear();
    ps2::ipu::reset(); // deliberately no synthetic SETIQ command
    ps2::ipu::write32(command,0);
    const auto flags=stream[16];
    stream.resize((stream.size()+15)&~std::size_t(15));
    for(std::size_t i=16;i<stream.size();i+=16)ps2::ipu::write_fifo(stream.data()+i);
    ps2::ipu::write32(command,0x40000000);
    ps2::ipu::write32(command+16,(std::uint32_t(flags)&~4u)<<16);
    ps2::ipu::write32(command,0x40000008);
    ps2::ipu::write32(command,0x10010000u|((std::uint32_t(flags)&4u)<<22));
    check(out.empty() && bool(help_ipu_fixture::scheduled),"IDEC ran before the callback");
    auto fn=std::exchange(help_ipu_fixture::scheduled,{});
    fn();
    check(out.size()==art::bytes && !(ps2::ipu::read32(command+4)&0x80000000u),
          "production IDEC did not emit a complete RGB plate");
    return out;
}

void help_plates(const char *assets) {
    namespace art=ps2::at1_save_phase_art;
    namespace help=ps2::at1_ui_text::help_art;
    using namespace menu_draw_fixture;
    constexpr unsigned rgb=0x1430000;
    check(art::illustrated_help==help::localize,"Help title hook was not installed");
    const auto source=help::topics.row(2,0)-8;
    const auto accepted=ld32(source);
    st32(source,ld32(help::topics.row(0,0)-8));
    check(help::title(2).empty(),"redirected Help title accepted");
    st32(source,accepted);
    for(unsigned i=0;i<help::topics.topics;++i)
        check(!help::title(i).empty(),"missing translated Help title");
    const auto page=std::find_if(std::begin(help::pages),std::end(help::pages),
        [](const auto &p){return p.topic==2 && p.legends.front().text==U"Гостиница";});
    check(page!=std::end(help::pages),"missing synthesis Help resource");
    std::vector<std::uint8_t> original(art::bytes,0x55);
    original[0]=17;original[1]=14;original[2]=19;
    copy_to_ram(rgb,original.data(),original.size());
    st32(0x58e058,rgb-0x6b640);st32(0xa7d628,640);st32(0xa7d62c,448);st32(0xa7d630,1);
    Cpu c{};baseline(c);
    c.r[23].w[0]=rgb;c.r[31].w[0]=0x134248;
    art::before_pack(c);
    check(ui::equal(rgb,original),"non-Help image matching only the first pixel was rewritten");

    // Exercise post-admission drawing without shipping any game artwork.
    refused_glyph=U'Л';
    help::paint_page(rgb,*page);
    check(ui::equal(rgb,original),"failed third caption left a half-localized page");
    refused_glyph=0;
    rasterized.clear();
    help::paint_page(rgb,*page);
    check(rasterized==U"ГрасмелкГостиницаЛагерь","incomplete synthesis Help labels");
    for(unsigned y=0;y<art::height;++y)for(unsigned x=0;x<art::width;++x) {
        const auto i=art::offset(x,y);
        const bool panel=(15<=y && y<50 && 248<=x && x<592) ||
            (70<=y && y<107 && ((132<=x && x<258) || (396<=x && x<510)));
        check(ld8(rgb+i+3)==original[i+3] && (panel || !std::memcmp(g_ram+rgb+i,original.data()+i,3)),
              "Help caption touched alpha, illustration or page counter");
    }
    check(!ui::equal(rgb,original),"Help caption emitted no ink");
    copy_to_ram(rgb,original.data(),original.size());
    rasterized.clear();
    help::paint_page(rgb,*page,U"Alchemy");
    check(rasterized==U"AlchemyГостиницаЛагерь","Help body geometry depended on title spelling");
    rasterized.clear();
    const help::Page plain{page->rgb,page->topic};
    help::paint_page(rgb,plain,U"Грасмелк");
    check(rasterized==U"Грасмелк","title text activated un-authored body panels");

    // Optional authenticated retail IPU inputs; neither assets nor derived
    // image pixels are tracked in the repository. Hit the production hook,
    // not paint_page(), with the decoder's actual stock register output.
    if(!assets)return;
    const auto root=std::filesystem::path(assets);
    for(const auto *name:{"HELP16_03.ipu","HELP16_07.ipu"}) {
        const bool pickup=std::string_view(name)=="HELP16_07.ipu";
        const auto frame=decode_help_plate(root/name);
        const auto verify=[&](bool painted) {
            unsigned heading=0,first=0,second=0;
            for(unsigned y=0;y<art::height;++y)for(unsigned x=0;x<art::width;++x) {
                const auto i=art::offset(x,y);
                const bool different=std::memcmp(g_ram+rgb+i,frame.data()+i,3)!=0;
                check(ld8(rgb+i+3)==frame[i+3],"Help hook touched alpha");
                if(!different)continue;
                check(painted,"Help hook bypassed admission");
                if(15<=y && y<50 && 248<=x && x<592)++heading;
                else if(pickup && 237<=y && y<262 && 293<=x && x<422)++first;
                else if(pickup && 262<=y && y<288 && 293<=x && x<554)++second;
                else check(false,"Help hook touched illustration outside lettering");
            }
            check(bool(heading)==painted && bool(first)==(pickup && painted) &&
                  bool(second)==(pickup && painted),"Help hook omitted a line");
        };
        copy_to_ram(rgb,frame.data(),frame.size());
        c.r[31].w[0]=0x134250;art::before_pack(c);verify(false);
        c.r[31].w[0]=0x134248;
        ui::state.mode=Mode::observe_only;art::before_pack(c);verify(false);
        ui::state.mode=Mode::present;
        rasterized.clear();
        art::before_pack(c);verify(true);
        check(rasterized==help::title(15)+(pickup?U"Тема беседы!Не забудьте подобрать":U""),
              "Help plate used a different title or legend");
    }
}

void check_popup(Cpu &c,const ui::Target &entry,bool japanese) {
    const auto derived=ld32(text);
    if(japanese) {
        check(derived==copy_slot+244 && ui::equal(copy_slot+244,entry.original),
              "JP field popup changed original slot");
        config.mode=Mode::present;ui::state.mode=Mode::present;
        return;
    }
    check(ui::equal(copy_slot+244,entry.original) && derived==ps2::at1_text::slots[0].pointer &&
          derived!=copy_slot+244,"popup lost its source at the stock copy");
    const auto &layout=ps2::at1_text::slots[0].layout;
    auto visible=[](std::span<const std::uint8_t> bytes) {
        auto pairs=glyphs(bytes);
        std::erase(pairs,translated_glyph_cp932(U' '));
        std::erase(pairs,0x4352u); // wrapping may replace a blank with CR
        return pairs;
    };
    // The catalog carries CP932 quotes. These Russian popup rows must
    // reach both the measured slot and glyph writer as real guillemets.
    auto expected=entry.target;
    for(std::size_t i=0;i+1<expected.size();i+=2) {
        const auto pair=unsigned(expected[i])*256+expected[i+1];
        if(pair!=0x8167 && pair!=0x8168)continue;
        const auto quote=translated_glyph_cp932(pair==0x8167?U'«':U'»');
        expected[i]=quote>>8;expected[i+1]=quote;
    }
    check(visible(layout)==visible(expected),"copy changed the localized text or button control");
    // IM00 is drawn by the prompt renderer, outside the ordinary glyph slice.
    if(!entry.controls.empty() && std::ranges::find(entry.controls,"IM00")!=entry.controls.end())return;
    cache(expected);baseline(c);
    c.r[4].w[0]=packet_context;c.r[5].w[0]=text;st8(text+31,255);
    recording=true;run(c,0x13233c);recording=false;
    std::erase(drawn,translated_glyph_cp932(U' '));
    check(drawn==visible(expected) && ld32(packet_context)>packets &&
          ld32(text)==derived && ui::state.scopes.empty(),
          "popup did not draw the localized layout");
}

void popup_source(unsigned source,bool japanese=false,unsigned wrapper=0) {
    const auto &entry=ui::state.targets.at(ui::find_source(source));
    ui::state.mode=japanese?Mode::observe_only:Mode::present;
    config.mode=ui::state.mode;
    Cpu c;baseline(c);c.r[4].w[0]=text;
    run(c,0x131a8c);
    st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
    baseline(c);
    if(wrapper) {
        c.r[4].w[0]=source;
        const auto mode=ld8(0xc40503);
        run(c,wrapper,0x13f2f4);
        st8(0xc40503,mode); // the 13f3e4 wrapper sets the confirmation mode
    } else {
        c.r[29].w[0]-=112;st64(c.r[29].w[0]+104,0x13f4ac);
        c.r[17].w[0]=copy_slot;c.r[30].w[0]=source;
        run(c,0x13f2ac,0x13f2f4);
    }
    check_popup(c,entry,japanese);
}

void popup(unsigned operand,bool japanese=false) {popup_source(ld32(operand),japanese);}

void menu_popups(bool japanese) {
    for(unsigned source:{0xa2cf98,0xa2d800,0xa3c380,0xa3ec08,0xa3f560,0xa3f590})
        popup_source(source,japanese,0x13f3c0);
    // Equipment mode 7 reads its question at owner+0x18000+2044.
    // The song menu supplies its own, byte-identical duplicate directly.
    for(unsigned source:{0xa41680,0xa41788,0xa417f0,0xa41958})
        popup_source(source,japanese,0x13f3e4);
    // Rirura's 17 slots include four quantity formats and two pickup
    // formats. A static popup consumes the original pointer directly.
    for(unsigned i:{0u,1u,2u,3u,4u,5u,10u,11u,13u,14u,16u})
        popup_source(ld32(0x896f10+4*i),japanese,0x13f3c0);

    // 328af0 selects a lesson from the pointer table. 32893c reads the
    // speaker and source in each row. Speaker -1 is valid for help text,
    // so the terminator is the null pointer, not the speaker.
    constexpr unsigned counts[]={11,6,11,6,6,3};
    std::set<unsigned> sources;
    for(unsigned lesson=0;lesson<std::size(counts);++lesson) {
        const auto base=ld32(0x8bdb38+4*lesson);
        for(unsigned row=0;row<counts[lesson];++row) {
            const auto source=ld32(base+8*row+4);
            sources.insert(source);
            popup_source(source,japanese,0x13f3c0);
        }
        check(!ld32(base+8*counts[lesson]+4),"installation lesson length drift");
    }
    check(sources.size()==32,"installation lesson source coverage drift");
}

ui::Bytes receipt_text(ui::Bytes format,const ui::Bytes &item) {
    constexpr std::array<std::uint8_t,2> mark{'%','s'};
    const auto at=std::search(format.begin(),format.end(),mark.begin(),mark.end());
    check(at!=format.end(),"receipt slot missing");
    const auto pos=at-format.begin();
    format.erase(at,at+2);format.insert(format.begin()+pos,item.begin(),item.end()-1);
    return format;
}

void item_categories(bool russian) {
    constexpr unsigned detail=owner+25484,widgets=0x421920,heading=0x421e30,source=detail+116;
    constexpr unsigned labels[]={0xa794c0,0xa794c8,0xa2d178,0xa2d158,0xa2d168,0xa794d0};
    std::array<unsigned,6> counts{};
    const auto &format=ui::state.targets.at(ui::find_source(0xa2d128));
    const auto previous=ld32(heading+24),next=ld32(heading+48);
    st32(heading+48,0); // terminate the retail widget list after this row
    constexpr unsigned callers[]{0x2c4988,0x2c657c,0x2e14a0,0x2e1558,0x2e15d0,0x312cf0};
    st32(0xc265dc,128);
    st32(detail,widgets);st32(detail+112,widgets);st32(detail+96,1);st32(detail+104,0);
    for(unsigned item=119;item<191;++item) {
        // The retail producer selects one of six uses, formats the heading
        // and installs the detail buffer in the Type 16 widget.
        Cpu c;baseline(c);st32(detail+100,item);c.r[4].w[0]=detail;
        run(c,0x2c58fc);
        check(ld32(heading+24)==source,"item category lost its detail buffer");
        const auto label=std::ranges::find_if(labels,[&](unsigned address) {
            const auto &name=ui::state.targets.at(ui::find_source(address));
            return ui::equal(source,receipt_text(format.original,name.original));
        });
        check(label!=std::end(labels),"unknown retail item category");
        const auto &name=ui::state.targets.at(ui::find_source(*label));
        const auto jp=receipt_text(format.original,name.original),ru=receipt_text(format.target,name.target);
        const bool first=++counts[label-labels]==1;
        // Exercise all retail callers and reject an unrelated call, a stale
        // buffer after switching items and a different detail in the parent.
        for(unsigned caller:callers)for(unsigned drift=0;drift<(russian && first?4u:1u);++drift) {
            st32(detail+100,drift==2?49:item);
            cache(ru,jp);baseline(c);
            const auto sp=c.r[29].w[0];
            st64(sp+2288,drift==3?detail+4:detail);st64(sp+2304,0x11e430);
            st64(sp+2336,0x2c6368);st64(sp+2368,caller==0x2c4988?owner:0);
            st64(sp+2440,drift==1?0x2c49a0:caller);
            c.r[29].w[0]=sp+2288;c.r[16].w[0]=detail;
            c.r[4].w[0]=packet_context;c.r[5].w[0]=heading;
            c.r[6].w[0]=60;c.r[7].w[0]=40;
            recording=true;run(c,0x119060,0x11e4e8);recording=false;
            auto expected=glyphs(russian && !drift?ru:jp);
            std::erase(expected,translated_glyph_cp932(U' '));
            std::erase(drawn,translated_glyph_cp932(U' '));
            if(drawn!=expected || ld32(packet_context)<=packets)
                throw std::runtime_error("item category "+std::to_string(item)+" caller "+std::to_string(caller)+
                    (russian?" RU":" JP")+" drift "+std::to_string(drift));
            check(ui::equal(source,jp) && ld32(detail+112)==widgets &&
                  ld32(heading+24)==source && ld32(sp+656)==source && ld16(sp+656+22)==18*16 &&
                  ld16(sp+656+24)==18*16 && ld32(sp+656+12)==(1824+40+112)*16 &&
                  c.r[29].w[0]==sp+2288 && ui::state.scopes.empty(),"item category failed to unwind");
        }
    }
    check(counts==std::array<unsigned,6>{24,9,3,8,9,19},"retail item category coverage drift");
    st32(heading+24,previous);st32(heading+48,next);
}

void department_store_pickup(bool russian) {
    // Q33's upper counter (#495) uses the second field caller, with the
    // message at SP+304. Resolve its payload from the retail room table.
    constexpr unsigned room=37;
    const auto object=ld32(0x835fc8+76*room);
    check(ld16(object)==54 && ld32(object+12)==std::bit_cast<unsigned>(6.0f),
          "department store upper pickup moved");
    const auto action=ld8(0x7ed570+40*ld16(object));
    check(ld32(0xa10654+4*action)==0x1beb34,"department store interaction changed");
    const auto payload=ld32(object+36);
    const auto id=ld16(payload),count=ld16(payload+2);
    check(id==852 && count==1,"department store pickup changed");
    field_pickup(id,count,false,russian,callers[1]);

    // Compare the copy and visible layout independently of the captured badge.
    const auto &name=ui::state.targets.at(ui::find_source(ld32(0x6ec334+16*(id-826))));
    const auto &fmt=ui::state.targets.at(ui::find_source(0xa0b2d0));
    auto message=[](const ui::Bytes &format,ui::Bytes item) {
        item.insert(item.begin(),{'I','M','2','1'});
        return receipt_text(format,item);
    };
    check(ui::equal(copy_slot+244,message(fmt.original,name.original)),"department store JP copy drift");
    if(russian)check(visible_reward(ps2::at1_text::slots[0].layout)==visible_reward(message(fmt.target,name.target)),
                     "department store name, badge or translation drift");
}

void learned_skills(bool russian) {
    const auto target=[](unsigned source)->const ui::Target & {
        return ui::state.targets.at(ui::find_source(source));
    };
    // Lyner learns one or two skills, skipping a previously acquired
    // middle slot. Jack uses his own actor and skill rows.
    for(unsigned test=0;test<4;++test) {
        const bool multiple=test==1,stale=test==3;
        const auto actor=test==2?3u:0u,first=actor?275u:264u;
        const auto stats=0xd03c70+228*actor,skills=stats+88;
        st8(stats,10);st32(stats+84,0);
        for(unsigned slot=0;slot<9;++slot) {
            const auto row=skills+12*slot,id=first+slot;
            const bool valid=slot==0 || (multiple && slot<=2);
            st16(row,valid?id:0xffff);
            st32(row+4,valid?0x6e64a0+24*(id+stale):0);
            st8(row+8,slot==1);
        }
        st16(owner,0);st32(owner+8,owner);st32(owner+32+11*4,0x308c90);
        st32(owner+1032,0);st16(owner+1036,actor);st32(owner+1052,0);
        st16(owner+1088,1);st16(owner+17412,0);
        const auto skill=[&](unsigned id)->const ui::Target & {
            const auto row=0x6e64a0+24*id;
            return target(ld8(ld32(row+4))?ld32(row+4):ld32(row));
        };
        auto entry=target(0xa40880);
        for(auto field:{&ui::Target::original,&ui::Target::target}) {
            auto list=receipt_text(target(0xa40860).*field,skill(first).*field);
            if(multiple)list=receipt_text(receipt_text(target(0xa40870).*field,list),skill(first+2).*field);
            entry.*field=receipt_text(receipt_text(entry.*field,target(ld32(0x6f2028+4*actor)).*field),list);
        }
        ui::state.mode=russian?Mode::present:Mode::observe_only;
        config.mode=ui::state.mode;
        Cpu c;baseline(c);c.r[4].w[0]=text;
        run(c,0x131a8c);
        st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
        // After the animation gate, run the actor loop, all three formatters,
        // mode 11 dispatch and confirmation popup through the stock copy.
        baseline(c);c.r[18].w[0]=owner;
        const auto mode=ld8(0xc40503);
        run(c,0x3088b4,0x13f2f4);
        st8(0xc40503,mode);
        check(ld16(owner)==11 && ui::equal(owner+58657,entry.original),
              "skill announcement changed the original name or list");
        check_popup(c,entry,!russian || stale);
    }
}

void procurement_offers(bool russian) {
    // All 15 stock tiers, including the three branch boundaries and
    // two-digit amounts. An impossible 14th item must retain the JP copy.
    for(unsigned tier=0;tier<=15;++tier) {
        const unsigned score=tier*10,variant=score<=20?0:score<=50?1:score<=90?2:3;
        const auto source=ld32(0x896f28+4*variant);
        auto entry=ui::state.targets.at(ui::find_source(source));
        ui::state.mode=russian?Mode::present:Mode::observe_only;
        config.mode=ui::state.mode;
        Cpu c;baseline(c);c.r[4].w[0]=text;
        run(c,0x131a8c);
        st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
        baseline(c);c.r[4].w[0]=score;
        run(c,0x1846f0);
        unsigned count=0;
        for(unsigned i=0;i<4;++i)count+=ld16(c.r[2].w[0]+2*i);
        check(count && count<=13,"unexpected procurement quantity");
        if(tier==15)count=14;
        ui::Bytes digits;
        for(char d:std::to_string(count))digits.insert(digits.end(),{0x82,std::uint8_t(0x4f+d-'0')});
        digits.push_back(0);
        entry.original=receipt_text(entry.original,digits);
        entry.target=receipt_text(entry.target,digits);
        // Execute the offer selection, number conversion, sprintf and copy.
        baseline(c);c.r[19].w[0]=owner;c.r[18].w[0]=count;
        const auto buffer=c.r[29].w[0];
        st16(owner+1036,0);st32(owner+2176,std::bit_cast<unsigned>(float(score)));
        run(c,0x2da938,0x13f2f4);
        check(ui::equal(buffer,entry.original) && ui::equal(buffer+256,digits),
              "procurement changed the offer or quantity buffer");
        check_popup(c,entry,!russian || tier==15);
    }
}

void card_receipts(bool russian) {
    // 18446c draws up to five rewards from one of 19 packs. Exercise the
    // union of actual candidates without depending on the random shuffle.
    std::set<unsigned> ids;
    for(unsigned pack=0;pack<19;++pack)for(unsigned slot=0;slot<50;++slot) {
        const auto id=ld16(0x6ec958+108*pack+6+2*slot);
        if(id!=0xffff)ids.insert(id);
    }
    const auto &fmt=ui::state.targets.at(ui::find_source(0xa2d0b0));
    unsigned marked=0;
    auto receipt=[&](unsigned id,bool stale) {
        check(id>=566 && id<925,"invalid pack reward");
        const auto address=id<674?0x6eab24+16*(id-566):
                           id<798?0x6eb1e8+24*(id-674):
                           id<826?0x6ebda8+52*(id-798):0x6ec334+16*(id-826);
        const auto &item=ui::state.targets.at(ui::find_source(ld32(address)));
        if(!stale && !item.controls.empty())++marked;
        Cpu c;baseline(c);c.r[4].w[0]=text;
        run(c,0x131a8c);
        st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
        st16(owner+0x7304,1);st16(owner+0x7306,id);
        st8(0xd26fb0+3*id+2,0);
        baseline(c);c.r[4].w[0]=owner;
        const auto source=c.r[29].w[0]-288;
        run(c,0x2c5290,0x2c52e8);
        auto jp=receipt_text(fmt.original,item.original);
        check(ui::equal(source,jp),"retail resolver or formatter changed");
        if(stale) {
            // Change the model code after capture, before the stock enqueue.
            const auto at=std::find(jp.begin(),jp.end(),'#');
            check(jp.end()-at>2 && at[1]=='1' && at[2]=='E',"expected ELMA card");
            at[2]='X';st8(source+(at-jp.begin())+2,'X');
        }
        run(c,0x2c5324,0x13f2f4);
        check(ui::equal(source,jp) && ui::equal(copy_slot+244,jp),"card receipt changed JP bytes");
        check(!ui::state.receipt.cpu,"card receipt survived copy");
        if(!russian || stale)check(ld32(text)==copy_slot+244,"JP card receipt replaced");
        else if(ld32(text)!=ps2::at1_text::slots[0].pointer || ld32(text)==copy_slot+244 ||
                visible_reward(ps2::at1_text::slots[0].layout)!=visible_reward(receipt_text(fmt.target,item.target)))
            throw std::runtime_error("untranslated card receipt "+std::to_string(id));
    };
    for(auto id:ids)receipt(id,false);
    check(ids.size()==299 && marked==41 && ids.contains(779),"card control coverage drift");
    receipt(779,true);
}

void item_receipts() {
    // The production grant formatter runs unchanged. Only its unrelated
    // item mutation is outside this slice. Three real resolver names from
    // different inventory families exercise the same receipt template.
    for (unsigned name:{0x9bde70u,0x9be878u,0x9bfb40u}) {
        const auto &item=ui::state.targets.at(ui::find_source(name));
        const auto &fmt=ui::state.targets.at(ui::find_source(0xa2d0b0));
        const auto jp=receipt_text(fmt.original,item.original),ru=receipt_text(fmt.target,item.target);
        check(!jp.empty() && !ru.empty(),"bad receipt fixture names");
        for (auto mode:{Mode::present,Mode::observe_only}) {
            ui::state.mode=mode;config.mode=mode;
            Cpu c;baseline(c);c.r[4].w[0]=text;
            run(c,0x131a8c);
            st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
            baseline(c);const auto sp=c.r[29].w[0];
            c.r[17].w[0]=owner;c.r[4].w[0]=sp;c.r[5].w[0]=fmt.source;
            c.r[2].w[0]=name;c.r[6].w[0]=name;c.r[31].w[0]=0x2c52e8;
            ui::receipt_observe(c,0x2c52e0);
            check((ui::state.receipt.cpu==&c)==(mode==Mode::present),"receipt capture failed");
            run(c,0x3d6918,0x2c52e8);
            check(ui::equal(sp,jp),"stock receipt formatter produced different bytes");
            c.r[4].d[0]=sp;c.r[5].d[0]=6;c.r[10].d[0]=1;c.r[31].d[0]=0x2c5344;
            if(mode==Mode::present) {
                check(c.r[29].w[0]==sp,"receipt formatter changed SP");
                check(c.r[17].w[0]==owner,"receipt formatter changed owner");
                check(ui::equal(sp,ui::state.receipt.jp),"receipt formatter differs from captured expectation");
            }
            ui::receipt_observe(c,0x2c533c);
            check(ui::state.receipt.enqueued==(mode==Mode::present),"receipt enqueue failed");
            c.r[29].w[0]=sp-128;st64(sp-24,0x13f3d8);st64(sp-16,0x2c5344);
            c.r[17].w[0]=copy_slot;c.r[30].w[0]=sp;
            run(c,0x13f2ac,0x13f2f4);
            check(ui::equal(copy_slot+244,jp) && ui::equal(sp,jp),"receipt changed canonical guest data");
            if(mode==Mode::present) {
                check(ld32(text)==ps2::at1_text::slots[0].pointer && ld32(text)!=copy_slot+244,
                      "receipt lost localized layout at copied owner");
                cache(ru);baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=text;st8(text+31,255);
                recording=true;run(c,0x13233c);recording=false;
                auto expected=glyphs(ru);std::erase(expected,translated_glyph_cp932(U' '));
                std::erase(drawn,translated_glyph_cp932(U' '));
                check(drawn==expected,"receipt glyph writer did not show translated full message");
            } else check(ld32(text)==copy_slot+244,"JP receipt was replaced");
            check(ui::state.receipt.cpu==nullptr,"receipt witness survived its consumption");
        }
    }
    config.mode=Mode::present;ui::state.mode=Mode::present;
}


void magic_results() {
    constexpr unsigned list=0x4a51a8, first=0x4a5268;
    // This fixture normally seeds fixed advances after configuring the UI.
    // Give this last case a wide proportional face and its normal flow scratch.
    ui::state.flow_offset=unsigned(ui::state.blob.size());
    ui::state.blob.resize(ui::state.blob.size()+ui::flow_slots*ui::flow_stride,0);
    const auto scratch=ui::state.base+ui::state.flow_offset;
    std::fill_n(g_ram+scratch,ui::flow_slots*ui::flow_stride,0);
    for(auto &entry:ui::state.metrics)if(entry.second.ink_right)entry.second={18,18};
    for(unsigned i=0;i<23;++i)st16(first+384*i+8,0xffff);
    // Cover both columns and the three definitions of 爆風弾. The producer
    // and glyph writer must agree on the same canonical song name.
    for(unsigned song=0;song<78;++song) {
        const auto definition=0x70b118+144*song,slot=song%23;
        const unsigned w=first+384*slot;
        Cpu c;baseline(c);st32(inputs,definition);c.r[17].w[0]=inputs;c.r[20].w[0]=slot;
        run(c,0x324358,0x324380);
        const auto src=ld32(w+24);
        check(src==ld32(definition),"magic result producer lost its ELF key");
        if(song==27 || song==56 || song==76)check(src==0x9baf20,"wrong shared magic result name");
        const auto &entry=ui::state.targets.at(ui::find_source(src));
        st16(w+8,0);
        for(bool russian:{false,true}) {
            ui::state.mode=russian?Mode::present:Mode::observe_only;
            cache(entry.target,entry.original);baseline(c);
            c.r[4].w[0]=packet_context;c.r[5].w[0]=list;c.r[6].w[0]=40;c.r[7].w[0]=60;
            st8(0xc265dc,128);magic_limit=russian?(1728+40+ld16(w+48+4)-4)*16:0;
            recording=true;run(c,0x119060,0x3248c4);recording=false;magic_limit=0;
            auto expected=glyphs(russian?entry.target:entry.original);
            std::erase(expected,translated_glyph_cp932(U' '));std::erase(drawn,translated_glyph_cp932(U' '));
            check(drawn==expected && ld32(packet_context)>packets,"wrong magic result glyphs");
            check(ld32(w+24)==src && ui::equal(src,entry.original) && ui::state.scopes.empty(),
                  "magic result changed the guest name or left an active scope");
        }
        st16(w+8,0xffff);
    }
}

void song_descriptions() {
    constexpr unsigned list=0x41be30,first=list+6*48,second=first+48;
    unsigned normal=0;
    for(unsigned song=0;song<78;++song) {
        const auto src=ld32(0x70b118+144*song+132);
        const auto &entry=ui::state.targets.at(ui::find_source(src));
        st32(owner+2188,inputs);st16(inputs+4,song);
        Cpu c;baseline(c);c.r[20].w[0]=owner;c.r[2].w[0]=src;
        run(c,0x31ce4c,0x31ced8);
        const auto left=owner+2198,right=owner+2219;
        const auto split=std::min<std::size_t>(20,entry.original.size()-1);
        check(ld32(first+24)==left && ld32(second+24)==right &&
              ui::equal(left,std::span(entry.original).first(split)) && !ld8(left+split) &&
              ui::equal(right,std::span(entry.original).subspan(split)),"stock song description producer changed");
        for(bool russian:{true,false}) {
            ui::state.mode=russian?Mode::present:Mode::observe_only;
            const auto &expected=russian?entry.target:entry.original;
            cache(entry.target,entry.original);baseline(c);
            c.r[20].w[0]=owner;c.r[4].w[0]=packet_context;c.r[5].w[0]=list;
            c.r[6].w[0]=(1728+40)*16;c.r[7].w[0]=(1824+60)*16;st8(0xc265dc,128);
            song_geometry=russian;song_cell=song_rows=0;song_text={};
            recording=true;run(c,0x1163b0,0x31d164);recording=false;
            song_geometry=false;
            if(russian) {
                check(song_rows==2 && !song_text[0].empty() && !song_text[1].empty(),
                      "song description did not use and restore both rows");
                std::u32string first_line;
                for(auto pair:glyphs(song_text[0]))first_line+=translated_glyph_scalar(pair);
                check(first_line.size()>1 && first_line.back()==U' ',"song description split a word");
                first_line.pop_back();
                check(std::ranges::count(first_line,U'«')==std::ranges::count(first_line,U'»'),
                      "song description split a quoted name");
                if(song==22)check(first_line==U"Никогда не знаешь,","song description ignored a clause boundary");
                const auto tail=first_line.substr(first_line.rfind(U' ')+1);
                for(auto link:{U"а",U"и",U"в",U"во",U"к",U"ко",U"о",U"с",U"со",U"у",U"за",U"из",U"на",U"от",U"по",
                               U"не",U"об",U"до",U"ни",U"но",U"для",U"без",U"при",U"под",U"над",U"или"})
                    check(tail!=link,"song description left a dangling link");
                auto joined=song_text[0];joined.pop_back();
                joined.insert(joined.end(),song_text[1].begin(),song_text[1].end());
                check(joined==entry.target,"song description lost bytes at the row boundary");
                if(song_cell==16*16)++normal;
            }
            auto desired=glyphs(expected);std::erase(desired,translated_glyph_cp932(U' '));
            std::erase(drawn,translated_glyph_cp932(U' '));
            check(drawn==desired,"song description did not reach both stock glyph rows");
            check(ld32(first+24)==left && ld32(second+24)==right &&
                  ui::equal(left,std::span(entry.original).first(split)) && !ld8(left+split) &&
                  ui::equal(right,std::span(entry.original).subspan(split)) && ui::state.scopes.empty(),
                  "song description changed original buffers or scope");
        }
    }
    // At 10/24 advance (5/24 blank) all authored descriptions must fit the
    // same style. A new outlier needs an editorial or layout fix, not scaling.
    check(normal==78,"song outliers reduced the common size");
    ui::state.mode=Mode::present;
}

}

namespace gen {
void check_song_restore(Cpu &c) {
    if(!song_geometry)return;
    const unsigned o=c.r[16].w[0];
    check(song_rows<2 && ld32(o)==owner+(song_rows?2219:2198) && ld16(o+22)==18*16 && ld16(o+24)==18*16 &&
          ld32(o+8)==(1728+40+12)*16 && ld32(o+12)==(1824+60+55+24*song_rows)*16 &&
          ui::state.scopes.empty() && ui::state.composed_saved.empty(),"song row style or pointer leaked after draw");
    ++song_rows;
}
void record_glyph(Cpu &c) {
    if(recording) {
        const auto current=ld32(c.r[16].w[0]+36);
        if(magic_limit) {
            const auto o=c.r[17].w[0],pen=ld32(c.r[16].w[0]+16);
            check(ld16(o+24)==ld16(o+22) && ld16(o+24)>=12*16 && pen+ld16(o+22)<=magic_limit,
                  "magic result distorted or overlapping remaining uses");
        }
        if(!song_geometry && !ui::state.composed_saved.empty()) {
            const auto o=c.r[17].w[0],pen=ld32(c.r[16].w[0]+16);
            const unsigned cell=ld16(o+22);
            const bool category=ld8(o+4)==17;
            const unsigned left=category?60+99-80:60+26;
            const unsigned middle=category?40+112+9:78+10+10;
            check(cell==ld16(o+24) && cell>=12*16 && cell<=16*16 &&
                  ld32(o+12)+cell/2==(1824+middle)*16,"composed heading distorted or off its row");
            check(pen>=(1728+left)*16 && pen+cell<=(1728+left+(category?160:202))*16,
                  "composed heading escaped its plate");
        }
        if(song_geometry) {
            const auto o=c.r[17].w[0],x=ld32(o+8),y=ld32(o+12),pen=ld32(c.r[16].w[0]+16);
            const unsigned cell=ld16(o+22);
            if(!song_cell)song_cell=cell;
            check(song_rows<2 && song_cell==cell && ld16(o+24)==cell &&
                  (cell==16*16 || cell==14*16 || cell==12*16),"song rows lost their shared square style");
            if(song_text[song_rows].empty())song_text[song_rows]=ui::state.composed_draw.target;
            const auto y0=(1824+60+55+24*song_rows)*16u;
            check(x==(1728+40+12)*16 && y+cell/2==y0+9*16 && pen>=x && pen-x+cell<=(song_rows?282u:190u)*16,
                  "song description crossed TOTAL or the right panel inset");
        }
        drawn.push_back(256u*ld8(current)+ld8(current+1));
    }
}
}

namespace ps2 {
void bad_entry(Cpu &,unsigned pc) {throw std::runtime_error("unexpected generated entry "+std::to_string(pc));}
void call(Cpu &c,unsigned address,unsigned depth) {c.pc=address;dispatch(c,0,depth);}
void dispatch(Cpu &c,unsigned,unsigned depth) {
    const auto address=c.pc&~kUnwind, entry=(address&0x3fff)/4;
    switch(address&~0x3fff) {
    case 0x114000:gen::unit_0005(c,gen::entries_0005[entry],depth);return;
    case 0x118000:gen::unit_0006(c,gen::entries_0006[entry],depth);return;
    case 0x130000:gen::unit_000C(c,gen::entries_000C[entry],depth);return;
    case 0x13c000:gen::unit_000F(c,gen::entries_000F[entry],depth);return;
    case 0x180000:gen::unit_0020(c,gen::entries_0020[entry],depth);return;
    case 0x184000:gen::unit_0021(c,gen::entries_0021[entry],depth);return;
    case 0x188000:gen::unit_0022(c,gen::entries_0022[entry],depth);return;
    case 0x198000:gen::unit_0026(c,gen::entries_0026[entry],depth);return;
    case 0x19c000:gen::unit_0027(c,gen::entries_0027[entry],depth);return;
    case 0x2c4000:gen::unit_0071(c,gen::entries_0071[entry],depth);return;
    case 0x2d4000:gen::unit_0075(c,gen::entries_0075[entry],depth);return;
    case 0x2d8000:gen::unit_0076(c,gen::entries_0076[entry],depth);return;
    case 0x308000:gen::unit_0082(c,gen::entries_0082[entry],depth);return;
    case 0x31c000:gen::unit_0087(c,gen::entries_0087[entry],depth);return;
    case 0x320000:gen::unit_0088(c,gen::entries_0088[entry],depth);return;
    case 0x324000:gen::unit_0089(c,gen::entries_0089[entry],depth);return;
    case 0x3d0000:gen::unit_00B4(c,gen::entries_00B4[entry],depth);return;
    case 0x3d4000:gen::unit_00B5(c,gen::entries_00B5[entry],depth);return;
    case 0x3d8000:gen::unit_00B6(c,gen::entries_00B6[entry],depth);return;
    case 0x3dc000:gen::unit_00B7(c,gen::entries_00B7[entry],depth);return;
    default:bad_entry(c,address);
    }
}
}

int main(int argc,char **argv) {
    try {
        check(argc==3 || argc==4,"ELF PACKAGE [PRIVATE_HELP_IPU_ROOT]");
        const auto elf=ps2::at1_text::read_file(argv[1],16u<<20);
        const auto ph=ps2::at1_text::word(elf,28);
        const auto size=ps2::at1_text::word(elf,ph+16);
        std::copy_n(elf.begin()+ps2::at1_text::word(elf,ph+4),size,g_ram+ps2::at1_text::word(elf,ph+8));
        std::string why;
        attempted=true;config.mode=Mode::present;config.targets.emplace_back();config.blob.resize(32);
        check(ui::configure(argv[2],elf,Mode::present,{},why),why.c_str());
        ui::state.proportional=true;seed_ui_fixture_metrics({5,0});
        config.proportional=true;config.virtual_ascii=true;config.font=ui::state.font;
        for(auto &metric:config.metrics)metric={10,10};
        config.blank={5,0};config.guest_blob=heap;
        std::copy(config.blob.begin(),config.blob.end(),g_ram+heap);
        check(ui::publish(heap+ui::state.pool_offset,why),why.c_str());
        st8(0xc40504,1); // active popup manager, skip unrelated setup at 13edf0
        for(float scale:{1.0f,0.75f}) {
            ::at1::camera::publish_x_scale(scale);
            for(bool russian:{false,true}) {
                ui::state.mode=russian?Mode::present:Mode::observe_only;
                config.mode=ui::state.mode;
                for(unsigned source:{0xa0b2e8,0xa0b308,0xa0b328,0xa105f8,0xa10608,0xa23498,0xa3f628,0xa3f638})
                    popup_source(source,!russian);
                popup(0x8949d4,!russian); // post-rest recovery, full reveal
                popup(0x8bbfc8,!russian); // synthesis new/old item decision
                menu_popups(!russian);
                procurement_offers(russian);
                learned_skills(russian);
                ui::state.mode=russian?Mode::present:Mode::observe_only;config.mode=ui::state.mode;
                item_categories(russian);
                card_receipts(russian);
                department_store_pickup(russian);
                for(unsigned i=0;i<925;++i)field_pickup(i,1,false,russian);
                for(auto caller:callers) {
                    field_pickup(226,12,false,russian,caller);
                    field_pickup(227,1,true,russian,caller);
                }
                field_pickup(925,1234,false,russian);
                field_pickup(226,1,false,russian,callers[0],true);
                for(unsigned id=0;id<254;++id)other_pickup(0x1beaac,russian,id);
                other_pickup(0x2db0d0,russian);
            }
        }
        ::at1::camera::publish_x_scale(1.0f);
        config.mode=Mode::present;ui::state.mode=Mode::present;
        rewards();
        choice_rows();
        help_plates(argc==4?argv[3]:nullptr);
        for(float scale:{0.75f,1.0f}) {
            ::at1::camera::publish_x_scale(scale);
            town_rows();
        }
        shop_number_labels();
        popup(0x82fb34); // plaza cat
        // Complete retail shop, five inn, and synthesis tutorial tables.
        // Each has its own pointer entries, independent of EVD translations.
        for(unsigned i=0;i<13;++i)popup(0x896f98+4*i);
        for(unsigned i=0;i<18;++i)
            for(unsigned j=0;j<11;++j)popup(0x715448+52*i+4*j);
        for(unsigned i=0;i<5;++i)
            for(unsigned j=0;j<5;++j)popup(0x8971d0+28*i+4*j);
        for(unsigned i=0;i<17;++i)popup(0x8bdaac+8*i);
        // Every distinct short field-interaction message, not just the
        // eight repeated records for the reported blocked exit.
        std::set<unsigned> field_sources;
        unsigned field_references=0;
        for(unsigned operand=0x7fbb00;operand<0x829520;operand+=4) {
            const auto source=ld32(operand);
            if(source<0xa10ac0 || source>0xa11700 || source%8)continue;
            ++field_references;
            if(field_sources.insert(source).second){popup(operand);popup(operand,true);}
        }
        check(field_sources.size()==72 && field_references==186,"field feedback coverage drift");
        item_receipts();
        for(float scale:{1.0f,0.75f}) {
            ::at1::camera::publish_x_scale(scale);
            song_descriptions();
        }
        magic_results();
        return 0;
    } catch (const std::exception &error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
