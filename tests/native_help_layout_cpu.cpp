// Reuse the existing controlled RAM, cache, native reader and AOT dispatcher.
#define main unrelated_ui_fixture_main
#include "native_ui_text_test.cpp"
#undef main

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
}
namespace gen {
void help_text_packet(Cpu &c) {text_packets.push_back({c.r[8].w[0],ld32(c.r[16].w[0]+2096)});}
void help_icon_packet(Cpu &c) {icon_packets.push_back(ld32(c.r[16].w[0]));}
void help_flush(Cpu &c,unsigned e) {
    check(e==259 && c.r[4].w[0]==packet_context,"unexpected Help flush");
    st32(packet_context+48,0);c.pc=c.r[31].w[0];
}
}

int main(int argc,char **argv) {try {
    check(argc==3,"ELF AT1UI01");
    auto elf=at1_text::read_file(argv[1],16u<<20);
    auto ph=at1_text::word(elf,28);auto ph_count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<ph_count;++i) {
        auto record=ph+32*i;if(at1_text::word(elf,record)!=1)continue;
        auto off=at1_text::word(elf,record+4),addr=at1_text::word(elf,record+8),len=at1_text::word(elf,record+16);
        check(addr+len<=kRamSize&&off+len<=elf.size(),"ELF PT_LOAD");
        std::copy_n(elf.data()+off,len,g_ram+addr);
    }
    std::string why;at1_text::NativeFontConfig font;
    check(ui::configure(argv[2],elf,at1_text::Mode::observe_only,font,why),why.c_str());
    check(ui::state.targets.size()==108,"illustrated source-bound package");
    ui::state.mode=at1_text::Mode::present;
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
    check(ui::publish(0xe00000,why),why.c_str());
    st32(0xc265dc,128);
    const auto select=[](Cpu &c,unsigned topic,unsigned page,unsigned table) {
        baseline(c);c.r[16].w[0]=owner;
        st16(owner+9816,topic);st16(owner+9818,page);st16(owner+9646,9);st32(owner+9824,table);
        call_native(c,0x2ccc60);
        return ld32(owner+7424);
    };
    const auto render=[](Cpu &c,unsigned w,unsigned pc,bool help=false) {
        baseline(c);auto sp=c.r[29].w[0];st64(sp+2216,0x1fff000);
        if(help) {
            st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);st64(sp+2272,0x11e4e8);
            st64(sp+2304,0x11e430);st64(sp+2336,0x2ccdf0);st64(sp+2320,owner);
        }
        c.r[21].w[0]=w;c.r[22].w[0]=x;c.r[30].w[0]=y;c.r[23].w[0]=packet_context;
        if(help) {
            c.r[31].w[0]=0x1163f4;c.pc=pc;
            for(unsigned i=0;i<4 && c.pc!=0x1163f4;++i)ps2::dispatch(c,0,0);
            check(c.pc==0x1163f4,"Help did not reach exact widget continuation");
        } else call_native(c,pc);
        check(c.r[29].w[0]==sp+2224,"actual widget return/stack");
    };
    const auto draw=[&](Cpu &c,const ui::Target &t,bool russian,unsigned w,bool help=false) {
        ui::Target cache=t;
        if(!russian) {cache.target=t.original;cache.ordinary.clear();ui::parse(cache,true);}
        prepare_cache(cache);text_packets.clear();icon_packets.clear();
        ui::state.mode=russian?at1_text::Mode::present:at1_text::Mode::observe_only;
        const auto before=ui::stats.draws, measured=ui::stats.measurements;
        render(c,w,0x117164,help);
        check(ui::stats.draws==before+unsigned(russian),"Help draw unexpectedly fell back to Japanese");
        check((ui::stats.measurements!=measured)==(help && russian),"scoped Help measure called for wrong owner or language");
        check(ui::state.scopes.empty() && ld32(w+24)==t.source,"Help draw scope/source restoration");
        unsigned count=0;Rect rect;std::set<unsigned> rows;
        for(auto p:text_packets) for(unsigned g=0;g<p.count;++g) {
            const auto a=ld32(p.begin+72+32*g),b=ld32(p.begin+88+32*g);
            rect.add(a,b);rows.insert(a>>16);++count;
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
    Cpu c{};unsigned tested=0,oversize=0,compacted=0,inline_icons=0;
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
            const auto [ru,rows]=draw(c,t,true,w);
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
    check(tested==108 && oversize==95 && compacted>=oversize && inline_icons==5,"Help geometry census");
    std::cout<<"stock_overlap="<<oversize<<'/'<<tested<<" fitted_overlap=0/"<<tested<<" rearranged="<<compacted
             <<" authored_inline_icons="<<inline_icons<<" (CPU packet rectangles, fixed advance)\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
