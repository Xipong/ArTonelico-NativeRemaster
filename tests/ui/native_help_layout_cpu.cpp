// Reuse the existing controlled RAM, cache, native reader and AOT dispatcher.
#define main unrelated_ui_fixture_main
#include "../native_ui_text_test.cpp"
#undef main
#include "at1_help_layout.hpp"
#include "at1_font_raster.hpp"
#include <functional>

// Controlled raster boundary only: production configure still prewarms every
// glyph, plans Help rows, reserves the shared immutable pool and publishes it.
// This fixture observes retail CPU packets, not Windows GDI or GS pixels.
namespace ps2::at1_text::font_backend {
unsigned controlled_advance=10;
bool rasterize(char32_t scalar,const NativeFontConfig &,Tile &out,
               std::string &error,NativeGlyphMetrics *metrics,int) {
    out.fill(0);error.clear();
    if(metrics)*metrics={scalar==U' '?5:int(controlled_advance),scalar==U' '?0:int(controlled_advance)};
    return true;
}
#ifdef _WIN32
bool prepare_label(const NativeFontConfig &,std::string &,LabelFont) {
    throw std::runtime_error("unexpected label font preparation in Help layout");
}
bool rasterize_label(char32_t,LabelTile &,std::string &,NativeGlyphMetrics &,LabelFont) {
    throw std::runtime_error("unexpected label raster in Help layout");
}
#endif
}

namespace {
struct Rect {
    int x0=65535,y0=65535,x1=0,y1=0;
    friend bool operator==(const Rect &, const Rect &)=default;
    void add(unsigned first,unsigned last) {
        x0=std::min(x0,int(first&65535));y0=std::min(y0,int(first>>16));
        x1=std::max(x1,int(last&65535));y1=std::max(y1,int(last>>16));
    }
};
struct Packet { unsigned begin,count; };
std::vector<Packet> text_packets;
std::vector<unsigned> icon_packets;
constexpr unsigned owner=0x1900000, illustrated=0x4357b0, plain=0x435390;
constexpr unsigned x=1728*16, y=1824*16;
Cpu help_entry;
std::array<std::uint8_t,180> help_object;
std::function<void(Cpu &)> alter_help;
unsigned help_yields{};
}
namespace gen {
void help_draw_begin(Cpu &c) {
    if(c.r[31].w[0]!=0x117640 ||
       ui::find_source(ld32(c.r[5].w[0]))==ui::state.targets.size())return;
    help_entry=c;
    std::copy_n(g_ram+c.r[5].w[0],help_object.size(),help_object.begin());
    if(alter_help)alter_help(c);
}
void help_text_packet(Cpu &c) {text_packets.push_back({c.r[8].w[0],ld32(c.r[16].w[0]+2096)});}
void help_icon_packet(Cpu &c) {icon_packets.push_back(ld32(c.r[16].w[0]));}
void help_flush(Cpu &c,unsigned e) {
    check(e==259 && c.r[4].w[0]==packet_context,"unexpected Help flush");
    st32(packet_context+48,0);c.pc=c.r[31].w[0];
}
}

int main(int argc,char **argv) {try {
    const auto arg=argc==4?std::string_view(argv[3]):std::string_view{};
    const bool wide=arg=="wide",descriptions=arg=="descriptions",profiles=arg=="profiles",details=arg=="details";
    check(argc==3 || wide || descriptions || profiles || details,"ELF AT1UI01 [wide|descriptions|profiles|details]");
    if(profiles || details)at1_text::font_backend::controlled_advance=12;
    if(wide)at1_text::font_backend::controlled_advance=24;
    if(descriptions)at1_text::font_backend::controlled_advance=16;
    auto elf=at1_text::read_file(argv[1],16u<<20);
    auto ph=at1_text::word(elf,28);auto ph_count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<ph_count;++i) {
        auto record=ph+32*i;if(at1_text::word(elf,record)!=1)continue;
        auto off=at1_text::word(elf,record+4),addr=at1_text::word(elf,record+8),len=at1_text::word(elf,record+16);
        check(addr+len<=kRamSize&&off+len<=elf.size(),"ELF PT_LOAD");
        std::copy_n(elf.data()+off,len,g_ram+addr);
    }
    std::string why;at1_text::NativeFontConfig font;font.proportional=true;
    at1_text::attempted=true;at1_text::config.mode=at1_text::Mode::present;
    at1_text::config.targets.emplace_back(); // already configured parent story pool
    check(ui::configure(argv[2],elf,at1_text::Mode::present,font,why),why.c_str());
    if(details) {
        std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
        check(ui::publish(0xe00000,why) && ui::state.targets.size()==816,"detail card package");
        constexpr unsigned detail=0x1900000;
        st8(detail+40,1);
        st32(0xc265dc,128);
        unsigned complete=0;
        // Render the Type-15 guest through both real row passes. The neighbouring
        // Type-20 count and first star are separate widgets, never part of text.
        const auto label=[&](unsigned w,unsigned limit,bool list,bool front,unsigned painter=0x31dce0) {
            const auto source=ld32(w+24);
            const auto &t=ui::state.targets.at(ui::find_source(source));
            const auto peer=ld32(w+48+16);
            const unsigned stock_cell=(ld32(w+20)?ld32(w+20):18)*16;
            unsigned rendered_cell=0;
            for(bool jp:{false,true}) {
                auto cached=t;
                if(jp){cached.target=t.original;cached.ordinary.clear();ui::parse(cached,true);}
                ui::state.mode=jp?Mode::observe_only:Mode::present;
                prepare_cache(cached);text_packets.clear();help_entry={};
                Cpu c;baseline(c);const auto sp=c.r[29].w[0];
                const auto caller=list?0x116480u:0x1163f4u;
                st64(sp+2216,caller);st64(sp+2232,detail);
                const bool direct=painter==0x31dce0 || painter==0x31d164;
                st64(sp+2256,list?0:direct?painter:0x11907c);
                const bool card=painter==0x2f10ac;
                st64(sp+2272,painter==0x2cbb08 || painter==0x2c65ac || painter==0x2c6368 || card?0x11e4e8:painter);
                if(painter==0x2cbb08)st64(sp+2224,detail);
                if(painter==0x2c6368){st64(sp+2224,detail);st64(sp+2440,0x2c4988);}
                st64(sp+2288,detail);
                st64(sp+2304,0x11e430);st64(sp+2336,painter);
                st64(sp+2280,list?(front?0x1426b8:0x142658):0);
                st64(sp+2352,list?0x14278c:0);st64(sp+2384,list?(painter==0x2c6dd4 || painter==0x31bff0?painter:0x31ae04):0);
                c.r[21].d[0]=w;c.r[22].d[0]=x;c.r[30].d[0]=y;c.r[23].d[0]=packet_context;
                const auto before=ui::stats.draws;
                const bool centered=ld32(w+12)==16;
                c.r[31].d[0]=caller;c.pc=centered?0x11724c:0x117164;
                for(unsigned i=0;i<10000 && c.pc!=caller;++i) {
                    c.pc&=~kUnwind;ps2::dispatch(c,0,0);
                }
                const auto o=help_entry.r[5].w[0];
                check(c.pc==caller && o==sp+(centered?656:464) && ld32(o)==source && ld32(w+24)==source &&
                      ld32(w+48+16)==peer && ui::state.scopes.empty() &&
                      ld32(o+8)==x+ld16(w+4)*16u && ld32(o+12)==y+ld16(w+6)*16u && ld16(o+22)==stock_cell && ld16(o+24)==stock_cell &&
                      ld8(o+30)==100 && ui::stats.draws==before+unsigned(!jp),"item label ownership or restore");
                const bool ingredient=w>=0x422010 && w<=0x422250;
                const bool level=source==0x9b5a38 && !list;
                const unsigned pitch=list?24:ingredient?22:painter==0x319f04?20:level?32:card?22:stock_cell/16;
                const unsigned centre=y+ld16(w+6)*16+stock_cell/2;
                unsigned glyphs=0,top=~0u,bottom=0;
                for(auto p:text_packets)for(unsigned g=0;g<p.count;++g) {
                    const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
                    const auto cell=(b&65535)-(a&65535),pos=cached.ordinary.at(glyphs++);
                    if(!jp) {
                        if(!rendered_cell)rendered_cell=cell;
                        check(cell==rendered_cell,"mixed glyph sizes in a single caption");
                        if(painter==0x31bff0 && source==0x9b9de0)
                            check(cell==16*16 && (a>>16)==y+ld16(w+6)*16+16,"song list role size or centering");
                    }
                    const auto m=ui::glyph_metric(cached.target[pos]*256u+cached.target[pos+1]);
                    const auto ink=jp || m==ui::state.metrics.end()?cell:(cell*m->second.ink_right+23)/24;
                    const auto height=(b>>16)-(a>>16);
                    check(cell==height,"distorted title, list row or counter caption");
                    top=std::min(top,a>>16);bottom=std::max(bottom,b>>16);
                    const bool fixed_face=!jp && (list || centered || painter==0x319f04 || ingredient || level);
                    if(fixed_face) {
                        check(cell>=10*16 && cell<=16*16 && ((a>>16)==top || (a>>16)==top+height),
                              "caption style or line spacing drift");
                        if(glyphs==1 && list)check((a&65535)==x+ld16(w+4)*16,"list indent drift");
                    }
                    if(!jp && !centered && (painter==0x2c6dd4 || painter==0x2c65ac)) {
                        const unsigned left=w==0x436b90?178:ld16(w+4);
                        check((a&65535)>=x+left*16 && (!ink || (b&65535)<=x+limit*16) &&
                              (list?cell>=12*16:height==16*16),
                              "collection title or naming field escaped its column");
                    } else if(!fixed_face)check(cell==height && cell<=stock_cell && cell>=9*16,"item label square cell");
                    if(jp || w==0x421c80)check(cell==stock_cell,"unexpected item label resize");
                    if(!jp && centered && ink) {
                        const unsigned left=2*ld16(w+4)-limit;
                        if((a&65535)<x+left*16 || (b&65535)>x+limit*16)
                            throw std::runtime_error("heading escaped its plate: source="+std::to_string(source)+
                                " glyph="+std::to_string(glyphs)+" left16="+std::to_string((a&65535)-x)+
                                " right16="+std::to_string((b&65535)-x)+" expected="+std::to_string(limit*16));
                    }
                    if(!jp && ink && ((a&65535)+ink>x+limit*16 || (b>>16)>centre+pitch*8 || (a>>16)<centre-pitch*8))
                        throw std::runtime_error("item label overlaps neighbour source="+std::to_string(source));
                }
                if(!jp && glyphs) {
                    check(top+bottom<=2*centre && top+bottom+1>=2*centre,"caption block off centre");
                    if(source==0x9c3a50 && list)check(bottom-top==2*rendered_cell,"long recipe must wrap");
                }
                check(glyphs==cached.ordinary.size(),"item label glyph loss");
                ++complete;
            }
            return rendered_cell;
        };
        // The last visible row on the second singer used to paint right
        // through the current / maximum counters. Rebind every row and pass.
        st32(detail,0x41c880);st32(detail+12,10);st32(detail+16,6);st32(detail+20,7);
        for(unsigned row=0;row<10;++row) {
            const auto w=0x41ca00+row*7*48;
            for(unsigned source:{0x9bb4d8u,0x9bb650u,0x9b9de0u,0x9bc3f0u}) {
                st32(w+24,source);
                for(bool front:{false,true})label(w,197,true,front,0x31bff0);
            }
        }
        // The scrolling list rebinds each slot to different sources; the number
        // ends at x=45, the divider at x=249, the scroll arrows start at x=257.
        st32(detail,0x41fd00);st32(detail+12,10);st32(detail+16,6);st32(detail+20,4);
        for(unsigned i=0;i<108;++i) {
            const auto w=0x41fe20+(i%10)*192;
            st32(w+24,ld32(0x6eab24+16*i));st32(w+48+16,i+1);
            for(bool front:{false,true})label(w,249,true,front,0x2c6dd4);
            // The preview reuses the list source on the 165px artwork.
            st32(0x436530+24,ld32(w+24));
            label(0x436530,161,false,false,0x2f10ac);
        }
        st32(detail,0x436a70);st32(detail+96,1);
        for(unsigned source:{0x9c3e58u,0x9c3a50u,0x9c3a60u}) {
            st32(0x436b30+24,source);
            label(0x436b30,254,false,false,0x2c65ac);
        }
        for(unsigned i=0;i<8;++i) {
            st32(0x436b90+24,ld32(0x6f2028+4*i));
            label(0x436b60,174,false,false,0x2c65ac);
            label(0x436b90,250,false,false,0x2c65ac);
        }
        // The flat selected slot (11:47, area 20) shares its descriptors
        // with the projected carousel, but uses an independent text painter.
        for(unsigned w:{0x42b190u,0x42b760u}) {
            st32(w+24,ld32(0x844418+20*4));st32(w+96+16,11);
            label(w,ld16(w+48+4)-12,false,false,0x30d5e8);
            label(w+48,ld16(w+96+4)-24-12,false,false,0x30d5e8);
        }
        constexpr unsigned equipment=0x436e90;
        st32(equipment+2*48+24,ld32(0x711d90+3*112));
        label(equipment+2*48,310,false,false,0x319f04);
        // Both song painters use level rows with a separate right-aligned GD amount.
        for(unsigned list:{0x42e670u,0x42f420u,0x4301d0u,0x41be30u}) {
            const bool battle=list==0x41be30;
            if(!battle) {
                st32(detail,list);
                const auto w=list+8*48;
                for(unsigned source:{0x9bb650u,0x9b9de0u}) {
                    st32(w+24,source);
                    check(label(w,269,false,false,0x2cbb08)==16*16,"song heading size");
                }
            }
            for(unsigned row=0;row<4;++row) {
                const auto w=list+(battle?16+row*8:46+row*7)*48;
                constexpr int costs[]={-3,12,3,-12};
                constexpr unsigned widths[]={24,24,12,36};
                st32(w+24,0x9b5a38);st32(w+48+16,static_cast<unsigned>(costs[row]));
                label(w,ld16(w+48+4)-widths[row]-4,false,false,battle?0x31d164:0x2cbb08);
            }
        }
        // Mode 4 synthesis has five widgets per row and a right-aligned
        // quantity. The unknown title has extra punctuation on both sides.
        st32(detail,0x41f070);st32(detail+12,10);st32(detail+16,6);st32(detail+20,5);
        for(unsigned row=0;row<10;++row) {
            const auto w=0x41f190+row*240;
            st32(w+24,0x9c3780);
            check(label(w,210,true,true)==16*16,"ordinary synthesis name not at the shared size");
            unsigned long_cell=0;
            for(unsigned count:{0u,3u,42u,127u}) {
                st32(w+24,count?0x9c3a50:0x9c3a60);st32(w+48+16,count);
                const auto cell=label(w,250-12*(count<10?1:count<100?2:3)-4,true,row==0);
                if(count==3)long_cell=cell;
                if(count)check(cell==long_cell,"synthesis name changed size with quantity");
            }
        }
        st32(detail,0x421920);st32(detail+112,0x421920);st32(detail+96,1);
        for(unsigned source:{0x9c3e58u,0x9c3a50u,0x9c3a60u}) {
            st32(0x421b00+24,source);
            label(0x421b00,269,false,false,0x2c6368);
        }
        label(0x421bf0,230,false,false,0x2c6368);
        for(unsigned w=0x422010;w<=0x422250;w+=192) {
            st32(w+24,0x9c3a50);
            label(w,220,false,false,0x2c6368);
        }
        constexpr unsigned table=0x41e110;
        st32(detail,table);st32(detail+12,6);st32(detail+16,6);st32(detail+20,4);
        for(unsigned i=0;i<340;++i) {
            const auto w=table+(6+(i%6)*4)*48;
            st32(w+24,ld32(0x7056c8+i*68));
            unsigned size=0;
            for(unsigned count:{3u,99u,127u}) {
                st32(w+48+16,count);
                const auto cell=label(w,224-12*(count<10?1:count<100?2:3)-4,true,count==3);
                if(count==3)size=cell;
                check(cell==size,"crystal size changed with quantity");
            }
        }
        for(unsigned w:{0x41db10u,0x41ded0u,0x428010u,0x4282e0u,0x421c80u})
            label(w,w==0x421c80?184u:ld16(w+48+4)-2u,false,false);
        for(unsigned list:{0x41d8d0u,0x41dc90u}) {
            st32(detail+2576,list);
            std::vector<unsigned> ids{9,13,138,140};
            for(unsigned id=226;id<566;++id)ids.push_back(id);
            for(unsigned id:ids) {
                Cpu c;
                baseline(c);st16(detail+104,id);c.r[17].d[0]=detail;c.r[16].d[0]=list;
                const auto source=id<20?ld32(0x711d90+id*112+108):
                    id<191?ld32(0x70f088+(id-119)*64+60):ld32(0x7056c8+(id-226)*68+64);
                const auto widget=list+9*48;
                call_native(c,0x31dc3c);
                check(ld32(widget+24)==source && ld32(widget+16)==0x607,"retail detail description resolver/store");
                const auto &t=ui::state.targets.at(ui::find_source(source));
                for(bool jp:{false,true}) {
                    auto cached=t;
                    if(jp){cached.target=t.original;cached.ordinary.clear();ui::parse(cached,true);}
                    ui::state.mode=jp?Mode::observe_only:Mode::present;
                    prepare_cache(cached);text_packets.clear();help_entry={};
                    baseline(c);const auto sp=c.r[29].w[0];
                    st64(sp+2216,0x1163f4);st64(sp+2232,detail);st64(sp+2256,0x31dce0);
                    c.r[21].d[0]=widget;c.r[22].d[0]=x;c.r[30].d[0]=y;c.r[23].d[0]=packet_context;
                    const auto before=ui::stats.draws;
                    c.r[31].d[0]=0x1163f4;c.pc=0x117164;
                    for(unsigned i=0;i<10000 && c.pc!=0x1163f4;++i) {
                        c.pc&=~kUnwind;ps2::dispatch(c,0,0);
                    }
                    const auto o=help_entry.r[5].w[0];
                    check(c.pc==0x1163f4 && o==sp+464 && ld32(o)==source && ld32(widget+24)==source &&
                          ui::state.scopes.empty() && ld16(o+22)==18*16 && ld16(o+24)==18*16 &&
                          ld16(o+28)==6*16 && ld8(o+30)==7,"detail card scope restore");
                    if(ui::stats.draws!=before+unsigned(!jp))
                        throw std::runtime_error("description fallback id="+std::to_string(id));
                    unsigned glyphs=0;
                    for(auto p:text_packets)for(unsigned g=0;g<p.count;++g) {
                        const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
                        const auto offset=cached.ordinary.at(glyphs++);
                        if(!jp) {
                            const auto cell=(b&65535)-(a&65535);
                            check(cell==(b>>16)-(a>>16),"detail glyph lost aspect");
                            check(cell==14*16 || cell==12*16,"unrecognised crystal body size");
                            const auto m=ui::glyph_metric(cached.target[offset]*256u+cached.target[offset+1]);
                            const auto ink=m==ui::state.metrics.end()?cell:(cell*m->second.ink_right+23)/24;
                            if(ink && ((a&65535)+ink>x+141*16 || (b>>16)>y+(ld16(widget+6)+67)*16))
                                throw std::runtime_error("detail ink outside card id="+std::to_string(id)+" x="+
                                    std::to_string(int((a&65535)+ink)-int(x))+" y="+std::to_string(int(b>>16)-int(y)));
                        }
                    }
                    check(glyphs==cached.ordinary.size(),"detail glyph loss");
                    ++complete;
                }
            }
        }
        for(unsigned source:{0xa5fc10u,0xa5fc48u,0xa5fc60u,0xa5fcc0u,0xa5fd08u,0xa5fd50u,0xa5fd98u}) {
            Cpu c;
            baseline(c);
            st32(detail+104,source);c.r[16].d[0]=detail;
            call_native(c,0x2c55a8);
            constexpr unsigned widget=0x418530;
            check(ld32(widget+24)==source,"retail footer source store");
            const auto &t=ui::state.targets.at(ui::find_source(source));
            for(bool jp:{false,true}) {
                auto cached=t;
                if(jp){cached.target=t.original;cached.ordinary.clear();ui::parse(cached,true);}
                ui::state.mode=jp?Mode::observe_only:Mode::present;
                prepare_cache(cached);text_packets.clear();icon_packets.clear();help_entry={};
                baseline(c);const auto sp=c.r[29].w[0];st64(sp+2216,0x1163f4);
                c.r[21].d[0]=widget;c.r[22].d[0]=x;c.r[30].d[0]=y;c.r[23].d[0]=packet_context;
                const auto before=ui::stats.draws;
                c.r[31].d[0]=0x1163f4;c.pc=0x117164;
                for(unsigned i=0;i<10000 && c.pc!=0x1163f4;++i) {
                    c.pc&=~kUnwind;ps2::dispatch(c,0,0);
                }
                check(c.pc==0x1163f4 && ld32(widget+24)==source && ui::state.scopes.empty() &&
                      ui::stats.draws==before+unsigned(!jp),"footer translation or JP owner changed");
                unsigned glyphs=0,ordinary=0;
                const auto pair=[&](unsigned at) {
                    const auto off=cached.ordinary.at(at);
                    return cached.target[off]*256u+cached.target[off+1];
                };
                for(auto p:text_packets)for(unsigned g=0;g<p.count;++g) {
                    const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
                    while(pair(ordinary)==0x8140)++ordinary; // stock blank advances without a packet
                    const auto m=ui::glyph_metric(pair(ordinary++));
                    ++glyphs;
                    const auto cell=(b&65535)-(a&65535);
                    const auto ink=jp || m==ui::state.metrics.end()?cell:(cell*m->second.ink_right+23)/24;
                    if(!jp && ink)
                        check((a&65535)+ink<=x+640*16 && (b>>16)<=y+44*16,
                              "translated footer outside stock plate");
                }
                unsigned blanks=0;
                for(auto off:cached.ordinary)blanks+=cached.target[off]==0x81 && cached.target[off+1]==0x40;
                check(glyphs==cached.ordinary.size()-blanks,"footer ordinary glyph loss");
                const auto icons=std::count_if(t.controls.begin(),t.controls.end(),[](const auto &v){return v.starts_with("IM");});
                check(icon_packets.size()==std::size_t(icons),"footer button glyph loss");
                for(auto p:icon_packets) {
                    const auto b=ld32(p+64);
                    if(!jp)check((b&65535)<=x+640*16 && (b>>16)<=y+44*16,"footer button outside plate");
                }
                ++complete;
            }
        }
        std::cout<<"detail cards: "<<complete<<" actual JP/RU source/consumer cases\n";
        return 0;
    }
    if(profiles) {
        std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
        check(ui::publish(0xe00000,why),why.c_str());
        constexpr unsigned panel=0x1900000,list=panel+212;
        st32(panel+52,x);st32(panel+56,y);st32(0xc265dc,128);
        const auto render=[&](unsigned slot,unsigned source,bool biography,bool foreign=false) {
            const auto &t=ui::state.targets.at(ui::find_source(source));
            const unsigned widget=list+slot*48;
            std::memcpy(g_ram+list,g_ram+(biography?0x41b980:0x41b470),(slot+1)*48);
            st32(widget+24,source);
            if(biography)st32(widget+16,0x40d);
            prepare_cache(t);text_packets.clear();help_entry={};
            Cpu c{};baseline(c);const auto sp=c.r[29].w[0];
            st64(sp+2216,0x1163f4);st64(sp+2232,panel);st64(sp+2256,0x2c09b8);
            st64(sp+2384,foreign?0x2c18f8:0x2c18f4);st64(sp+2400,panel);
            c.r[21].w[0]=widget;c.r[22].w[0]=x;c.r[30].w[0]=y;c.r[23].w[0]=packet_context;
            c.r[31].w[0]=0x1163f4;c.pc=0x117164;c.budget=5000000;
            const auto before=ui::stats.draws;
            for(unsigned i=0;i<10000 && c.pc!=0x1163f4;++i) {
                c.pc&=~kUnwind;ps2::dispatch(c,0,0);
            }
            const auto o=help_entry.r[5].w[0];
            check(c.pc==0x1163f4 && o==sp+464 && ld32(o)==source && ui::state.scopes.empty() &&
                  ld32(o+8)==x+ld16(widget+4)*16u && ld32(o+12)==y+ld16(widget+6)*16u &&
                  ld16(o+22)==18*16 && ld16(o+24)==18*16 && ld8(o+30)==(biography?13:100),
                  "profile did not restore the retail type-15 owner");
            if(ui::stats.draws!=before+1)throw std::runtime_error("profile rejected source "+std::to_string(source));
            Rect rect;unsigned glyph=0;std::set<unsigned> rows;
            for(auto p:text_packets)for(unsigned g=0;g<p.count;++g) {
                const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
                const auto offset=t.ordinary.at(glyph++);
                const auto m=ui::glyph_metric(t.target[offset]*256u+t.target[offset+1]);
                const auto cell=(b&65535)-(a&65535);
                check(cell==(b>>16)-(a>>16),"profile glyph stretched");
                const auto ink=m==ui::state.metrics.end()?cell:(cell*m->second.ink_right+23)/24;
                if(ink) {rect.add(a,(b&0xffff0000)|((a&65535)+ink));rows.insert(a>>16);}
            }
            check(glyph==t.ordinary.size() && !rows.empty(),"profile lost or duplicated letters");
            check(rows.size()<=(biography?14:1),"profile row overflow");
            if(biography)check(rect.x0>=int(x)+27*16 && rect.x1<=int(x)+261*16 &&
                                rect.y0>=int(y)+21*16 && rect.y1<=int(y)+329*16,"profile outside paper");
            return rect;
        };
        const auto age=render(9,0x94d388,false);
        check(age.x1<=int(x)+67*16,"profile overlaps age digits");
        for(unsigned actor=0;actor<8;++actor)for(unsigned i=0;i<3;++i) {
            const auto a=render(20+2*i,ld32(0x41b830+i*96+24),false);
            const auto b=render(21+2*i,ld32(0x890bf8+actor*28+i*4),false);
            check(a.x1+4*16<=b.x0 && b.x1<=int(x)+268*16,"profile fields overlap or escape card");
        }
        check(render(21,ld32(0x890bf8),false,true).x0==int(x)+70*16,"foreign profile row moved");
        for(unsigned i=0;i<43;++i)render(15,ld32(0x890cd0+12*i),true);
        std::cout<<"profiles: 43 biographies and 8 sets of personal details; full type-15 ink and unwind\n";
        return 0;
    }
    if(descriptions) {
        std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
        check(ui::publish(0xe00000,why) && ui::state.targets.size()==6,"description fixture package");
        constexpr unsigned items=0x1900000, detail=items+25484, items_widgets=0x421920;
        constexpr unsigned item_body=0x421ec0, skill_body=0x436110;
        st32(0xc265dc,128);
        st32(detail,items_widgets);st32(detail+112,items_widgets);st32(detail+96,1);
        const auto render=[&](Cpu &c,const ui::Target &t,unsigned widget,bool japanese,bool foreign) {
            auto cached=t;
            if(japanese){cached.target=t.original;cached.ordinary.clear();ui::parse(cached,true);}
            prepare_cache(cached);text_packets.clear();help_entry={};
            baseline(c);const auto sp=c.r[29].w[0];
            st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);
            if(widget==item_body) {
                st64(sp+2224,detail);st64(sp+2272,0x11e4e8);st64(sp+2304,0x11e430);
                st64(sp+2288,detail);st64(sp+2336,0x2c6368);st64(sp+2368,items);st64(sp+2440,foreign?0x2c49a0:0x2c4988);
            } else {
                st64(sp+2272,0x32a198);st64(sp+2328,foreign?0x1cf528:0x1cf524);
            }
            c.r[21].w[0]=widget;c.r[22].w[0]=x;c.r[30].w[0]=y;c.r[23].w[0]=packet_context;
            const auto before=ui::stats.draws;
            c.r[31].w[0]=0x1163f4;c.pc=0x117164;c.budget=5000000;
            for(unsigned i=0;i<10000 && c.pc!=0x1163f4;++i) {
                c.pc&=~kUnwind;ps2::dispatch(c,0,0);
            }
            check(c.pc==0x1163f4,"description did not reach its widget continuation");
            const auto o=help_entry.r[5].w[0];
            check(o==sp+464 && ld32(o)==t.source && ld32(widget+24)==t.source && ui::state.scopes.empty(),
                  "description constructor, publication or unwind");
            check(ld16(o+22)==18*16 && ld16(o+24)==18*16 && ld16(o+28)==(widget==item_body?4:6)*16 &&
                  ld8(o+30)==(widget==item_body?13:9),"description stock style changed");
            check(ui::stats.draws==before+unsigned(!japanese),"description translation or JP fallback changed");
            Rect rect;unsigned glyph=0;std::set<unsigned> rows;
            for(auto p:text_packets)for(unsigned g=0;g<p.count;++g) {
                const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
                const auto offset=cached.ordinary.at(glyph++);
                if(cached.target[offset]!=0xf0 || cached.target[offset+1]!=0x40) {
                    const auto cell=(b&65535)-(a&65535);
                    check(cell==(b>>16)-(a>>16),"description glyph quad lost aspect");
                    const auto m=ui::glyph_metric(cached.target[offset]*256u+cached.target[offset+1]);
                    const auto ink=japanese || m==ui::state.metrics.end()?cell:(cell*m->second.ink_right+23)/24;
                    rect.add(a,(b&0xffff0000)|((a&65535)+ink));rows.insert(a>>16);
                }
            }
            check(glyph==cached.ordinary.size(),"description dropped or duplicated text");
            if(!japanese && !foreign) {
                const auto right=widget==item_body?24+234:13+162;
                const auto bottom=widget==item_body?151+88:83+96;
                if(rows.size()>4 || rect.x1>int(x)+right*16 || rect.y1>int(y)+bottom*16) {
                    std::cerr<<"description "<<std::hex<<t.source<<std::dec<<" rows="<<rows.size()
                             <<" relative ink right="<<(rect.x1-int(x))/16.0<<" bottom="<<(rect.y1-int(y))/16.0<<'\n';
                    throw std::runtime_error("description ink exceeded its four-row aperture");
                }
            }
            return std::pair{rect,rows.size()};
        };
        Cpu c{};
        for(const auto [id,source]:{std::pair{63u,0x9c42d8u},std::pair{49u,0x9c4f98u},
                std::pair{38u,0x9c2578u},std::pair{118u,0x9c41c8u},std::pair{214u,0x9c1650u}}) {
            baseline(c);st16(detail+100,id);c.r[21].w[0]=detail;c.r[16].w[0]=items_widgets;
            call_native(c,0x2c5d60); // real item class/table resolver and descriptor store
            check(ld32(item_body+24)==source && ld32(item_body+16)==0x040d,"retail Items descriptor producer drift");
            const auto &t=ui::state.targets.at(ui::find_source(source));
            const auto fitted=render(c,t,item_body,false,false);
            check(ui::items_card_draw(help_entry,help_entry.r[5].w[0]),"real Items constructor did not match card aperture");
            check(id!=49 || fitted.second==4,"Brooch did not exercise the fourth authored row");
            ui::state.mode=Mode::observe_only;
            check(render(c,t,item_body,true,true)==render(c,t,item_body,true,false),"Items changed Japanese stock geometry");
            ui::state.mode=Mode::present;
        }
        // Capture the complete current campaign translation, not the synthetic
        // oversized edit used by the excerpt/refusal test.
        ui::state.metrics.clear();
        for(auto ch:ui::state.glyphs)
            ui::state.metrics.emplace_back(translated_glyph_cp932(ch),at1_text::NativeGlyphMetrics{ch==U' '?5:11,ch==U' '?0:11});
        // The controlled font changes advances, not the production index
        // contract: glyph_metric uses encoded-pair order, which differs from
        // Unicode order for translated ASCII, Cyrillic and punctuation.
        std::stable_sort(ui::state.metrics.begin(),ui::state.metrics.end(),
            [](const auto &a,const auto &b){return a.first<b.first;});
        for(auto ch:ui::state.glyphs)
            check(ui::glyph_metric(translated_glyph_cp932(ch))!=ui::state.metrics.end(),
                  "controlled Skill metrics lost their encoded-pair index");
        const auto &skill=ui::state.targets.at(ui::find_source(0x9a2600));
        constexpr unsigned skill_record=0x1904000;
        st32(skill_record+20,skill.source);st32(skill_body+16,0x0609);
        baseline(c);c.r[2].w[0]=skill_record;c.r[16].w[0]=0x435f90;
        call_native(c,0x32a090);
        check(ld32(skill_body+24)==skill.source,"retail Skill descriptor producer drift");
        render(c,skill,skill_body,false,false);
        check(ui::skill_card_draw(help_entry,help_entry.r[5].w[0]),"real Skill constructor did not match card aperture");
        std::cout<<"descriptions: real lookup/store and type-15 draw; Items=5 (Brooch=4 rows), Skill=1; full RU, square cells, exact unwind and JP control\n";
        return 0;
    }
    check(ui::state.targets.size()==201,"complete source-bound Help package");
    check(!ui::state.help_pages.empty() && at1_text::config.external_ranges.size()==1 &&
          at1_text::config.external_ranges[0]==std::pair{ui::state.pool_offset,unsigned(ui::state.blob.size())} &&
          std::equal(ui::state.blob.begin(),ui::state.blob.end(),at1_text::config.blob.begin()+ui::state.pool_offset),
          "derived Help pages were not cold-reserved in the shared immutable pool");
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
    check(ui::publish(0xe00000,why),why.c_str());
    const auto plain_layouts=std::count_if(ui::state.help_pages.begin(),ui::state.help_pages.end(),[](const auto &p){return !p.illustrated;});
    const auto illustrated_layouts=ui::state.help_pages.size()-plain_layouts;
    std::cout<<"cold plain Help layouts="<<plain_layouts<<"/90 ordinary+CR pages; illustrated="<<illustrated_layouts
             <<" (controlled "<<at1_text::font_backend::controlled_advance<<"/24 advance)\n";
    for(const auto &t:ui::state.targets)if(t.help_page<ui::state.help_pages.size()) {
        const auto &p=ui::state.help_pages[t.help_page];
        const unsigned height=p.illustrated?136:314;
        check(p.layout.lines*(p.cell+p.gap)<=height && p.layout.offsets.size()==t.ordinary.size() &&
              p.layout.offsets.size()<=255 && p.layout.bytes.size()<=4096 && ui::equal(p.pointer,p.layout.bytes),
              "cold Help row/operation/byte bound");
        for(unsigned i=0;i<t.ordinary.size();++i)
            check(std::equal(t.target.begin()+t.ordinary[i],t.target.begin()+t.ordinary[i]+2,
                             p.layout.bytes.begin()+p.layout.offsets[i]),"Help changed ordinary glyph order/identity");
        unsigned source_at=0,derived_at=0;
        while(source_at+1<t.target.size()) {
            if(t.target[source_at]!='C')while(p.layout.bytes.at(derived_at)=='C') {
                check(p.layout.bytes.at(derived_at+1)=='R',"Help inserted non-CR control");derived_at+=2;
            }
            check(t.target[source_at]==p.layout.bytes.at(derived_at) &&
                  t.target[source_at+1]==p.layout.bytes.at(derived_at+1),"Help moved/deleted authored controls or bytes");
            source_at+=2;derived_at+=2;
        }
        check(!p.layout.bytes.at(derived_at),"Help changed terminal control placement");
    }
    st32(0xc265dc,128);
    const auto select=[](Cpu &c,unsigned topic,unsigned page,unsigned table) {
        baseline(c);c.r[16].w[0]=owner;
        st16(owner+9816,topic);st16(owner+9818,page);st16(owner+9646,9);st32(owner+9824,table);
        call_native(c,0x2ccc60);
        return ld32(owner+7424);
    };
    const auto render=[](Cpu &c,unsigned w,unsigned pc,bool help=false) {
        baseline(c);c.budget=dialogue_budget;auto sp=c.r[29].w[0];st64(sp+2216,0x1fff000);
        if(help) {
            st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);st64(sp+2272,0x11e4e8);
            st64(sp+2304,0x11e430);st64(sp+2336,0x2ccdf0);st64(sp+2320,owner);
        }
        c.r[21].w[0]=w;c.r[22].w[0]=x;c.r[30].w[0]=y;c.r[23].w[0]=packet_context;
        if(help) {
            c.r[31].w[0]=0x1163f4;c.pc=pc;
            for(unsigned i=0;i<10000 && c.pc!=0x1163f4;++i) {
                c.pc&=~kUnwind;ps2::dispatch(c,0,0);
                for(const auto &scope:ui::state.scopes)if(scope.help_page!=~0u) {
                    ++help_yields;
                    check(ld32(scope.object)==ui::state.help_pages.at(scope.help_page).pointer && ld8(scope.object+30)==255,
                          "yielded Help scope lost its immutable pointer/columns");
                }
            }
            check(c.pc==0x1163f4,"Help did not reach exact widget continuation");
        } else call_native(c,pc);
        check(c.r[29].w[0]==sp+2224,"actual widget return/stack");
    };
    const auto draw=[&](Cpu &c,const ui::Target &t,bool russian,unsigned w,bool help=false,bool fallback=false,bool raw=false) {
        ui::Target cache=t;
        if(!russian) {cache.target=t.original;cache.ordinary.clear();ui::parse(cache,true);}
        prepare_cache(cache);text_packets.clear();icon_packets.clear();
        ui::state.mode=(russian&&!raw)||fallback?at1_text::Mode::present:at1_text::Mode::observe_only;
        const auto before=ui::stats.draws, measured=ui::stats.measurements;
        if(raw)st32(w+24,t.pointer);
        render(c,w,0x117164,help);
        if(raw){check(ld32(w+24)==t.pointer,"raw Help pointer changed");st32(w+24,t.source);}
        check(ui::stats.draws==before+unsigned(russian&&!raw),"Help draw unexpectedly fell back to Japanese");
        const bool derived=ui::state.proportional && t.help_page<ui::state.help_pages.size();
        check((ui::stats.measurements!=measured)==(help && russian && w==illustrated+480 && !derived),"scoped Help measure called for wrong owner or language");
        check(ui::state.scopes.empty() && ld32(w+24)==t.source,"Help draw scope/source restoration");
        if(russian && help && derived) {
            const auto object=help_entry.r[5].w[0];
            const bool has_art=w==illustrated+480;
            check(at1_help_layout::draw_owner(help_entry,object,has_art) &&
                  !at1_help_layout::draw_owner(help_entry,object,!has_art),
                  "restored Help object matched the wrong panel");
            // Keep the text box, source and style intact. A stale selection
            // from the other paper must still fail on both draw paths.
            const auto selected=ld32(owner+7424);
            st32(owner+7424,has_art?plain:illustrated);
            check(!at1_help_layout::draw_owner(help_entry,object,has_art),"Help accepted a foreign panel selector");
            st32(owner+7424,selected);
            check(ld32(object)==t.source && ld8(object+30)==help_object[30] &&
                  ld16(object+22)==18*16 && ld16(object+24)==18*16 && ld16(object+28)==4*16 &&
                  std::equal(help_object.begin()+48,help_object.begin()+174,g_ram+object+48),
                  "Help did not restore original pointer, cell, gap, N and all 126 layout bytes");
        }
        unsigned count=0,ordinary=0;Rect rect;std::set<unsigned> rows;
        const auto key=[&](unsigned i) {const auto at=cache.ordinary.at(i);return cache.target[at]*256u+cache.target[at+1];};
        for(auto p:text_packets) for(unsigned g=0;g<p.count;++g) {
            const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
            while(key(ordinary)==0x8140)++ordinary; // stock blank emits no packet
            // F040 retains its glyph operation/quad at the row edge, but its
            // tile is inkless. The paper bound is for visible text.
            if(!derived || !russian || !help || key(ordinary)!=ui::flow::ui_plain_space) {
                rect.add(a,b);rows.insert(a>>16);
            }
            ++count;++ordinary;
        }
        unsigned blanks=0;
        for(auto at:cache.ordinary)blanks+=cache.target[at]==0x81 && cache.target[at+1]==0x40;
        check(count==cache.ordinary.size()-blanks,"Help dropped or duplicated ordinary glyphs");
        const auto icons=std::count_if(t.controls.begin(),t.controls.end(),[](const auto &v){return v.starts_with("IM");});
        check(icon_packets.size()==std::size_t(icons),"Help dropped or duplicated an inline image");
        for(auto p:icon_packets) rect.add(ld32(p+48),ld32(p+64));
        return std::pair{rect,rows.size()};
    };
    const auto draw_art=[&](Cpu &c,unsigned widget) {
        // The full list draw supplies tint and packet scratch for each widget;
        // our type-0 slice starts after that common per-widget setup.
        st64(0xa80000-22664,0x80808080);
        std::fill_n(g_ram+packets,80,0);
        st32(packet_context,packets);st32(packet_context+48,0);
        render(c,widget,0x118b58);
        check(ld32(packet_context)==packets+80,"illustration did not emit one native sprite packet");
    };
    if(wide) {
        Cpu c;
        for(const auto [topic,source]:{std::pair{1u,0xa306f8u},std::pair{6u,0xa312e8u}}) {
            check(select(c,topic,0,0x891780)==plain,"wide-font Help owner");
            const auto &t=ui::state.targets.at(ui::find_source(source));
            check(t.help_page==~0u,"oversize Help page bypassed vertical panel bound");
            const auto baseline=draw(c,t,false,plain+864,true);
            check(draw(c,t,false,plain+864,true,true)==baseline,"oversize Help fallback changed Japanese geometry");
        }
        std::cout<<"oversize metrics: two recorded long pages retained exact Japanese fallback\n";
        return 0;
    }
    check(plain_layouts==90,"ordinary+CR plain Help cold-plan census");
    check(illustrated_layouts>0,"ordinary+CR illustrated Help cold-plan census");
    ui::state.proportional=false; // retain the existing fixed-advance illustrated census
    Cpu c{};unsigned tested=0,oversize=0,compacted=0,inline_icons=0,stock_refusals=0;
    for(auto [table,topics] : {std::pair{0x891280u,16u},std::pair{0x891780u,73u}})
        for(unsigned topic=0;topic<topics;++topic)for(unsigned page=0;page<9;++page) {
            const auto record=table+80*topic+8+8*page,src=ld32(record);
            if(!src)break;
            const auto image=static_cast<std::int16_t>(ld16(record+4));
            const auto widgets=select(c,topic,page,table);
            if(image<0) {check(widgets==plain && ld32(plain+888)==src,"plain Help owner changed");continue;}
            check(widgets==illustrated && ld32(widgets+504)==src && ld16(widgets+536)==image,"illustrated Help source identity");
            const auto w=widgets+480, art=widgets+528;
            const auto descriptor=ld32(art)+20*unsigned(image);
            check(ld16(descriptor+10)==256 && ld16(descriptor+12)==256,"art descriptor dimensions drift");
            const auto bank=0xae0000-5408+ld16(descriptor)*320;
            st32(bank,0xffffffff); // simulated resident native sprite texture
            draw_art(c,art);
            std::array<std::uint8_t,80> original_art;
            std::copy_n(g_ram+packets,original_art.size(),original_art.begin());
            const auto art_a=ld32(packets+48),art_b=ld32(packets+64);
            Rect art_rect;art_rect.add(art_a,art_b);
            check(art_rect.y0==y+178*16 && art_rect.y1==y+(178+256)*16 && art_rect.x0==x+26*16,
                  "source sprite geometry differs from its authored canvas");
            auto found=ui::find_source(src);check(found<ui::state.targets.size(),"translated Help row missing");
            const auto &t=ui::state.targets[found];
            const auto jp=draw(c,t,false,w);
            check(jp==draw(c,t,false,w,true),"Japanese Help geometry changed");
            // A long translation can exceed the generic 16-bit width guard.
            // Verify its real unscoped JP fallback, then measure stock overlap
            // by giving the original painter the raw translated string directly.
            const auto object=help_entry.r[5].w[0];
            const bool raw=!ui::admission(t,object);
            if(raw) {
                ++stock_refusals;
                check(jp==draw(c,t,false,w,false,true),"unscoped long page changed JP fallback");
            }
            const auto [ru,rows]=draw(c,t,true,w,false,false,raw);
            oversize+=ru.y1>art_rect.y0;
            const auto [fit,fit_rows]=draw(c,t,true,w,true);
            compacted+=fit!=ru || fit_rows!=rows;
            inline_icons+=icon_packets.size();
            if(src==0x00a31510) {
                const auto &[ja,ja_rows]=jp;
                std::cout<<"00932510 image=67 jp_rows="<<ja_rows<<" jp_bottom="<<(ja.y1-int(y))/16.0
                         <<" ru_rows="<<rows<<" ru_bottom="<<(ru.y1-int(y))/16.0
                         <<" fitted_rows="<<fit_rows<<" fitted_bottom="<<(fit.y1-int(y))/16.0
                         <<" artwork_top="<<(art_rect.y0-int(y))/16.0<<'\n';
                check(ja.y1<=art_rect.y0 && ru.y1>art_rect.y0,"retail geometry did not reproduce the Russian overlap");
            }
            if(fit.y1>art_rect.y0 || fit.x1>int(x)+(24+252)*16) {
                std::cerr<<std::hex<<src<<std::dec<<" fit="<<(fit.x1-int(x))/16.0<<','<<(fit.y1-int(y))/16.0
                         <<" cell="<<ld16(0x1800000+486)/16<<" rows="<<fit_rows<<'\n';
                throw std::runtime_error("illustrated Help text outside reserved box");
            }
            draw_art(c,art);
            check(ld32(packet_context)==packets+original_art.size() &&
                  std::equal(original_art.begin(),original_art.end(),g_ram+packets),"Help art packet changed with translated layout");
            ++tested;
        }
    std::cout<<"stock_overlap="<<oversize<<'/'<<tested<<" fitted_overlap=0/"<<tested<<" rearranged="<<compacted
             <<" authored_inline_icons="<<inline_icons<<" (CPU packet rectangles, fixed advance)\n";
    // Current RU package on the unmodified stock path, before Help fitting.
    // At 13 columns only six stock lines fit above the art. 99 current
    // translations cross that boundary; one also exceeds 65535 width units.
    check(tested==108 && oversize==99 && stock_refusals==1 && compacted>=oversize && inline_icons==5,"Help geometry census");
    ui::state.proportional=true;
    // Every ordinary+CR illustrated page now takes the same measured word
    // path. Verify actual packet boundaries and full glyph order, not just
    // a synthetic fit score; include the four pages shown in the recording.
    unsigned planned=0;std::set<unsigned> shown;
    for(auto [table,topics] : {std::pair{0x891280u,16u},std::pair{0x891780u,73u}})
        for(unsigned topic=0;topic<topics;++topic)for(unsigned page=0;page<9;++page) {
            const auto record=table+80*topic+8+8*page,src=ld32(record);
            if(!src)break;
            if(ld16(record+4)==65535u)continue;
            const auto &t=ui::state.targets.at(ui::find_source(src));
            // Illustrated pages with icons are verified above.
            if(std::ranges::any_of(t.controls,[](const auto &tag){return tag!="CR";}))continue;
            check(t.help_page<ui::state.help_pages.size(),"plain illustrated Help missing whole-word plan");
            check(select(c,topic,page,table)==illustrated,"illustrated Help selected wrong widget");
            const auto &plan=ui::state.help_pages.at(t.help_page);
            check(plan.illustrated && plan.cell>=12,"illustrated Help profile too small or wrong aperture");
            const auto [rect,rows]=draw(c,t,true,illustrated+480,true);
            check(rows<=plan.layout.lines && rect.x1<=int(x)+(24+252)*16 && rect.y1<=int(y)+(178-3)*16,
                  "illustrated measured Help crossed paper or art boundary");
            // Each inserted CR follows a blank or an existing compound
            // hyphen rather than an interior Russian letter. The cold byte provenance test
            // above separately proves no glyph or authored control was lost.
            const auto blank=at1_text::translated_glyph_cp932(U' ');
            unsigned source_at=0;
            for(unsigned at=0;at+1<plan.layout.bytes.size();at+=2) {
                const auto pair=std::uint16_t(plan.layout.bytes[at]*256u+plan.layout.bytes[at+1]);
                const auto expected=std::uint16_t(t.target[source_at]*256u+t.target[source_at+1]);
                if(pair==0x4352 && pair!=expected) {
                    check(at>=2,"unexpected leading Help line break");
                    const auto previous=std::uint16_t(plan.layout.bytes[at-2]*256u+plan.layout.bytes[at-1]);
                    const auto scalar=ps2::at1_text::translated_glyph_scalar(previous);
                    check(previous==blank || previous==0x8140 || scalar==U'-' || scalar==U'‐',
                          "illustrated Help automatic wrap split a word");
                } else {check(pair==expected,"illustrated Help changed authored bytes");source_at+=2;}
            }
            if(src==0xa30da8 || src==0xa30f18 || src==0xa31510 || src==0xa31668)shown.insert(src);
            ++planned;
        }
    check(planned==illustrated_layouts && shown.size()==4,"video Help regression rows missing or unplanned");
    std::cout<<"illustrated word-wrapped="<<planned<<" recorded=4\n";
    for(auto [topic,page,source] : {std::array{1u,0u,0xa306f8u},std::array{6u,0u,0xa312e8u},std::array{7u,1u,0xa314c8u}}) {
        check(select(c,topic,page,0x891780)==plain && ld32(plain+888)==source,"recorded plain Help source drift");
        const auto at=ui::find_source(source);check(at<ui::state.targets.size(),"recorded plain Help translation missing");
        const auto &t=ui::state.targets[at];
        std::cout<<"plain Help source="<<std::hex<<source<<std::dec<<" glyphs="<<t.ordinary.size()<<'\n';
        const auto [rect,rows]=draw(c,t,true,plain+864,true);
        unsigned previous_y=0, index=0;Rect visible;
        for(auto packet:text_packets)for(unsigned glyph=0;glyph<packet.count;++glyph) {
            const auto row=ld32(packet.begin+72+32*glyph)>>16;
            const auto ordinary=t.ordinary.at(index);
            if(std::uint16_t(t.target[ordinary]*256+t.target[ordinary+1])!=at1_text::translated_glyph_cp932(U' '))
                visible.add(ld32(packet.begin+72+32*glyph),ld32(packet.begin+88+32*glyph));
            if(index && row!=previous_y) {
                const auto before=t.ordinary[index-1],current=t.ordinary[index];
                const auto space=at1_text::translated_glyph_cp932(U' ');
                const auto pair=[&](unsigned p){return std::uint16_t(t.target[p]*256+t.target[p+1]);};
                check(pair(before)==space || pair(current)==space || current>before+2,
                      "plain Help automatic wrap split a Russian word");
            }
            previous_y=row;++index;
        }
        std::cout<<"derived lines="<<rows<<" right="<<(rect.x1-int(x))/16.0
                 <<" bottom="<<(rect.y1-int(y))/16.0<<" count="<<index<<'\n';
        check(index==t.ordinary.size() && visible.x1<=int(x)+(24+252)*16 && visible.y1<=int(y)+(39+314)*16,
              "plain Help text width, height or glyph count");
        check(ld16(0x1800000+486)==18*16 && ld16(0x1800000+492)==4*16,
              "plain Help changed original font size or row gap");
    }
    check(select(c,1,0,0x891780)==plain,"long Help lifecycle owner");
    const auto &long_page=ui::state.targets.at(ui::find_source(0xa306f8));
    const auto uninterrupted=draw(c,long_page,true,plain+864,true);
    const auto object=help_entry.r[5].w[0];
    check(at1_help_layout::draw_owner(help_entry,object,false) && !ui::admission(long_page,object),
          "recorded long Help does not isolate scoped admission from generic rejection");
    const auto object_bytes=help_object;
    for(const auto [address,value]:{
        std::pair{plain+4,1u},std::pair{plain+4,0x10000u},std::pair{plain+16,300u},std::pair{plain+20,400u},
        std::pair{0x56e288u,0x40000000u},std::pair{0x56e28cu,0x40000000u},
        std::pair{owner+9824,0x891280u},std::pair{owner+9816,6u},
        std::pair{0x891780u+80+12,0u},std::pair{plain+864+16,0x040eu}}) {
        const auto original=ld32(address);st32(address,value);
        Cpu rejected=help_entry;const auto refusals=ui::stats.refusals;
        check(!at1_help_layout::draw_owner(rejected,object,false),"Help accepted a foreign source/rectangle/scale/column layout");
        check(!ui::observe(rejected,0x13233c) && ui::stats.refusals==refusals+1 && ui::state.scopes.empty() &&
              std::equal(object_bytes.begin(),object_bytes.end(),g_ram+object),
              "unrecognized Help owner altered text state instead of rejecting");
        st32(address,original);
    }
    // A real retail fallback draw follows a changed paper origin. Warm only
    // its original Japanese cache; no translated packets may appear.
    alter_help=[](Cpu &){st32(plain+4,1);};
    const auto rejected=draw(c,long_page,false,plain+864,true,true);
    alter_help={};st32(plain+4,0);
    check(rejected==draw(c,long_page,false,plain+864,true),"foreign Help owner changed original fallback geometry");
    ui::state.proportional=false;
    check(rejected==draw(c,long_page,false,plain+864,true,true),"fixed font mode incorrectly used proportional Help plan");
    ui::state.proportional=true;
    dialogue_budget=37;
    check(draw(c,long_page,true,plain+864,true)==uninterrupted,"yielded Help changed completed native packet rectangles");
    dialogue_budget=5000000;
    std::cout<<"source/geometry refusals=10, scoped draw yields="<<help_yields<<'\n';
    check(help_yields,"Help test did not yield inside the derived draw");
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
