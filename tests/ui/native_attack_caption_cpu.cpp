// Actual UI observer; controlled glyph metrics and ready immutable publication.
#include "../../native/at1_text_overlay.cpp"
#include "../native_ui_text_fixture.hpp"
#ifdef CAPTION_AOT
#include "units.hpp"
#endif
#include <iostream>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2::kernel {
bool allocate_text_blob(Cpu&,std::uint32_t,std::uint32_t,std::span<const TextProtectedSpan>,std::uint32_t&,std::string&) {
    throw std::runtime_error("unexpected allocation");
}
}
using namespace ps2;
namespace ui=ps2::at1_ui_text;
void check(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}

constexpr unsigned source=0x9a2550, translated=0x1500000, plate=0x1600000;
constexpr unsigned sp=0x1700000, object=sp+656, ctx=0x1800000;
constexpr unsigned template_addr=0x4a3b28, width=214, cell=320;

void add_metric(char32_t ch) {
    const int advance=ch==U' '?6:ch==U'й'?10:ch==U'Ш'?24:13;
    ui::state.metrics.emplace_back(at1_text::translated_glyph_cp932(ch),at1_text::NativeGlyphMetrics{advance,advance});
}
void sort_metrics() {
    std::stable_sort(ui::state.metrics.begin(),ui::state.metrics.end(),
                     [](const auto &a,const auto &b){return a.first<b.first;});
}
void target(std::u32string_view text) {
    auto &t=ui::state.targets.front(); t.target.clear();t.ordinary.clear();ui::state.metrics.clear();
    for(auto ch:text) {
        const auto pair=at1_text::translated_glyph_cp932(ch);
        check(pair!=0,"fixture glyph encoding");
        t.ordinary.push_back(unsigned(t.target.size()));t.target.push_back(pair>>8);t.target.push_back(pair&255);
        add_metric(ch);
    }
    // This controlled font boundary supplies the prepared metric table that
    // normal font configuration publishes, independent of text glyph order.
    sort_metrics();
    t.target.push_back(0);std::copy(t.target.begin(),t.target.end(),g_ram+translated);
}

Cpu pass(unsigned part,unsigned alpha,bool same_owner=true,unsigned box=width) {
    Cpu c{};c.budget=5000000;c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=sp;c.r[31].w[0]=0x117640;
    c.r[4].w[0]=ctx;c.r[5].w[0]=object;c.r[21].w[0]=template_addr+48*part;
    c.r[22].w[0]=(1728+320-box/2)*16;c.r[23].w[0]=ctx;
    st32(plate,template_addr);st32(plate+0x60,1);
    st16(plate+8,320-box/2);
    st32(plate+0x64,0x00010000);st32(plate+0x68,box);
    st32(plate+0x6c,0x00030001);st32(plate+0x70,source);
    st32(plate+0x74,0x00030002);st32(plate+0x78,source);
    const auto w=c.r[21].w[0];
    st16(template_addr+48+4,box/2);st16(template_addr+96+4,box/2+2);
    st32(template_addr+16,box);st32(w+24,source);
    st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);st64(sp+2272,0x11e4e8);
    st64(sp+2288,plate);st64(sp+2304,0x11e430);st64(sp+2320,plate);
    st64(sp+2336,same_owner?0x2b99e4:0x2cda90);
    std::fill_n(g_ram+object,180,0);
    st32(object,source);st32(object+8,(1728+320+2*(part-1))*16);st32(object+12,(1824+79-part)*16);
    st8(object+4,17);st8(object+19,alpha);st8(object+30,100);
    st16(object+22,cell);st16(object+24,cell);st16(object+174,100);st16(object+176,100);
    return c;
}

void finish(Cpu &c,unsigned x) {
    c.r[29].w[0]=sp-2160;c.r[16].w[0]=object;ui::observe(c,0x1324fc);
    check(ld32(object)==source && ld32(object+8)==x && ld16(object+22)==cell && ui::state.scopes.empty(),
          "text pointer, pen and cell must be restored");
}

#ifdef CAPTION_AOT
namespace ps2 {
bool preempt(Cpu &){throw std::runtime_error("unexecuted scheduler boundary");}
void breakpoint(Cpu &,std::uint32_t pc){throw std::runtime_error("AOT breakpoint "+std::to_string(pc));}
void dispatch(Cpu &c, unsigned, unsigned){throw std::runtime_error("unexpected indirect dispatch "+std::to_string(c.pc));}
}

struct Draw {
    unsigned left,right,y,alpha,cell,source;
};
static std::vector<Draw> draws;
static std::vector<std::pair<unsigned,unsigned>> chrome;
struct PublishedAttackPass { unsigned stock, paint, widget, x, alpha; };
static std::vector<PublishedAttackPass> chain_passes;
static bool chain_capture=false;

namespace gen {
void center(Cpu &measure,unsigned o,unsigned depth) {
    // The original 1325d0/1326a0 centering instructions consume the live object.
    measure.r[4].w[0]=o;measure.r[5].w[0]=ctx+88;measure.r[6].w[0]=ctx+92;
    measure.r[31].w[0]=0x132458;
    unit_000C(measure,200,depth+1);
    check(measure.pc==0x132458,"caption centering did not return");
}
void chrome_sink(Cpu &c) {
    check(c.r[21].w[0]==template_addr,"unexpected plate raster");
    const auto shape=c.r[5].w[0];
    if(chain_capture) {
        chrome.emplace_back(ld32(shape),ld32(shape+8));
        c.pc=c.r[31].w[0];return;
    }
    if(ld32(template_addr+16)==74 && ld32(plate+0x7c)==119) {c.pc=c.r[31].w[0];return;}
    chrome.emplace_back(ld32(shape),ld32(shape+8));
    check(ld32(shape+24)==0x49df60 && ld32(shape+8)==ld32(plate+0x68)*16,"authored plate did not consume the producer width");
    c.pc=c.r[31].w[0];
}
void caption_sink(Cpu &c,unsigned depth) {
    const auto input=c;
    const auto p=c.r[29].w[0], o=c.r[5].w[0], anchor=ld32(o+8);
    const auto saved=ld16(o+22);
    if(chain_capture) {
        const auto stock=ld32(o);
        ui::observe(c,0x13233c);
        const auto &title=ui::state.targets.at(ui::find_source(stock));
        auto measure=c;
        center(measure,o,depth);
        check(ld16(o+22)==cell && ld16(o+24)==cell &&
              ld32(ctx+88)+title.ordinary.size()*cell/2==anchor,
              "campaign title moved off center or changed aspect ratio");
        chain_passes.push_back({stock,ld32(o),c.r[21].w[0],anchor,ld8(o+19)});
        c.r[29].w[0]=p-2160;c.r[16].w[0]=o;
        ui::observe(c,0x1324fc);
        check(ld32(o)==stock && ld32(o+8)==anchor && ld16(o+22)==saved,
              "chained attack did not restore the authored object");
        c=input;c.pc=c.r[31].w[0];return;
    }
    if(ld32(template_addr+16)==74 && ld32(plate+0x7c)==119) {
        check(ld32(o)!=source,"early caption identity");
        ui::observe(c,0x13233c);
        check(ld32(o)!=translated && ui::state.scopes.empty(),"unpublished caption localized early");
        c=input;c.pc=c.r[31].w[0];return;
    }
    check(ld32(o)==source && ld16(o+24)==cell,"unexpected type-16 draw source");
    ui::observe(c,0x13233c);
    const bool ru=ld32(o)==translated;
    const unsigned size=ld16(o+22);
    check(size==cell && ld16(o+24)==cell,"attack title must keep its 20x20 glyph cell");
    Cpu measure=c;
    center(measure,o,depth);
    const auto left=ld32(ctx+88), y=ld32(ctx+92);
    unsigned right=left+size;
    if(ru) {
        for(std::size_t i=0;i+1<ui::state.targets.front().ordinary.size();++i) {
            st32(ctx+36,translated+unsigned(2*i));st16(ctx+60,100);
            measure.r[16].w[0]=ctx;measure.r[17].w[0]=o;measure.r[15].w[0]=size;
            ui::metric(measure,0x1321d4);right+=measure.r[15].w[0];
        }
    } else right=left+8*size;
    draws.push_back({left,right,y,ld8(o+19),size,ld32(o)});
    measure.r[29].w[0]=p-2160;measure.r[16].w[0]=o;
    ui::observe(measure,0x1324fc);
    check(ld32(o)==source && ld32(o+8)==anchor && ld16(o+22)==saved,"real widget scope was not restored");
    c=input;c.pc=c.r[31].w[0];
}
}

struct Route {
    unsigned width;
    std::vector<std::array<std::uint8_t,128>> animation;
    std::vector<Draw> draws;
    std::vector<std::pair<unsigned,unsigned>> chrome;
};

auto authored_route(at1_text::Mode mode) {
    ui::state.mode=mode;
    std::fill_n(g_ram+plate,128,0);
    st8(plate+47,128);
    Cpu c{};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=sp;c.r[31].w[0]=0x1fff000;c.budget=5000000;
    c.r[4].w[0]=plate-0xdfe60;
    c.r[5].w[0]=(0x6e7d60-0x6e64a0)/24;
    gen::unit_003D(c,35,0);
    const auto box=ld32(plate+0x68);
    check(c.pc==0x1fff000 && ld32(plate+0x7c)==120,"retail action did not publish its banner");
    Route result{box,{},{},{}};
    draws.clear();chrome.clear();
    for(unsigned i=0;i<123;++i) {
        c.r[4].w[0]=ctx;c.r[5].w[0]=plate;c.r[31].w[0]=0x1fff000;
        gen::unit_006E(c,122,0);
        check(c.pc==0x1fff000 && c.r[29].w[0]==sp,"retail banner update did not unwind");
        auto &snap=result.animation.emplace_back();std::copy_n(g_ram+plate,128,snap.begin());
        // Only the original X/width operands may differ between locales.
        std::fill_n(snap.begin()+8,2,0);
        std::fill_n(snap.begin()+0x48,4,0);
        std::fill_n(snap.begin()+0x50,4,0);
        std::fill_n(snap.begin()+0x68,4,0);
    }
    check(!chrome.empty() && draws.size()==2*chrome.size() && ld32(plate+0x7c)==0,"retail caption did not animate and expire");
    result.draws=draws;result.chrome=chrome;
    return result;
}

void prove_action_catalog(const std::filesystem::path &catalog,std::span<const std::uint8_t> elf) {
    std::string error;
    const auto configured=ui::configure(catalog,elf,at1_text::Mode::observe_only,{},error);
    check(configured,error.c_str());
    for(auto ch:ui::state.glyphs)add_metric(ch);
    sort_metrics();
    constexpr unsigned end=309, exit_pc=0x1fff000;
    unsigned named=0, new_titles=0;
    for(unsigned index=0;index<=end;++index) {
        Cpu c{};
        c.r[4].w[0]=index;
        c.r[31].w[0]=exit_pc;
        gen::unit_0020(c,302,0); // 183dec, select the actual retail action descriptor
        check(c.pc==exit_pc,"action descriptor selector did not return");
        const auto row=c.r[2].w[0];
        if(index==end) {
            check(!row,"out-of-range action unexpectedly selected");
            break;
        }
        check(row,"in-range retail action descriptor missing");
        c.r[4].w[0]=row;
        gen::unit_0020(c,303,0); // 183e14, exact source used by 1f4318's banner
        check(c.pc==exit_pc && c.r[2].w[0],"action title selector did not return a source");
        const auto title=c.r[2].w[0];
        if(!ld8(title))continue;
        ++named;
        const auto target_index=ui::find_source(title);
        if(target_index==ui::state.targets.size())
            throw std::runtime_error("untranslated retail action slot "+std::to_string(index));
        if(index>=232 && index<=263)++new_titles;
        const auto &target=ui::state.targets[target_index];
        const auto layout=ui::attack_caption_layout(target);
        // Check the full-cell bound separately, even for long alternate titles
        // that only fit with proportional advances. Never shrink a glyph quad.
        const auto full=target.ordinary.size()*20+58;
        if(target.target==target.original || (full<=640 ? layout.cell!=cell ||
           layout.ink_width!=target.ordinary.size()*cell || layout.plate_width!=full : layout.plate_width!=0))
            throw std::runtime_error("invalid full-cell campaign banner at slot "+std::to_string(index));
        ui::state.proportional=true;
        const auto proportional=ui::attack_caption_layout(target);
        ui::state.proportional=false;
        if(proportional.cell!=cell || !proportional.ink_width || proportional.plate_width>640 ||
           proportional.plate_width*16<proportional.ink_width+58*16)
            throw std::runtime_error("invalid proportional campaign banner at slot "+std::to_string(index));
    }
    check(named==298 && new_titles==32,"retail nonempty action selector coverage drift");

    chain_capture=true;
    ui::state.mode=at1_text::Mode::present;
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+translated);
    const auto published=ui::publish(translated,error);
    check(published,error.c_str());
    std::fill_n(g_ram+plate,128,0);
    st8(plate+47,128);
    constexpr struct {unsigned index, source;} actions[]{
        {181,0x9a1d30},{300,0x9a2e90},{264,0x9a2550},{181,0x9a1d30},
        {215,0x9a2158}, // empty alternate-font run before the title
    };
    for(const auto &[index,source]:actions) {
        Cpu c{};
        c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=sp;c.r[31].w[0]=exit_pc;c.budget=5000000;
        c.r[4].w[0]=plate-0xdfe60;c.r[5].w[0]=index;
        gen::unit_003D(c,35,0);
        check(c.pc==exit_pc && ld32(plate+0x7c)==120,"retail chained attack did not start");
        const auto target=ui::state.targets[ui::find_source(source)].pointer;
        chain_passes.clear();chrome.clear();
        unsigned frames_drawn=0;
        for(unsigned tick=0;tick<123;++tick) {
            c.r[4].w[0]=ctx;c.r[5].w[0]=plate;c.r[31].w[0]=exit_pc;
            gen::unit_006E(c,122,0);
            check(c.pc==exit_pc && c.r[29].w[0]==sp,"retail chained attack update did not unwind");
            if(!chain_passes.empty()) {
                const auto center=(1728+320)*16;
                check(chain_passes.size()==2 && chrome.size()==1,"attack did not draw both title passes over one plate");
                check(chrome.front().second==ld32(plate+0x68)*16 &&
                      chrome.front().first+chrome.front().second/2==center,"new plate lost its centered author bounds");
                check(chain_passes[0].x==center && chain_passes[1].x==center+32 &&
                      chain_passes[0].alpha==chain_passes[1].alpha,
                      "plate face and shadow changed their source anchors or opacity");
                ++frames_drawn;
            }
            for(const auto &pass:chain_passes) {
                if(pass.stock!=source || pass.paint!=target) {
                    std::ostringstream message;
                    message<<"chained action "<<index<<" tick "<<tick<<" widget "<<std::hex<<pass.widget
                           <<" stock "<<pass.stock<<" paint "<<pass.paint<<" expected "<<source;
                    throw std::runtime_error(message.str());
                }
            }
            chain_passes.clear();chrome.clear();
        }
        check(frames_drawn>100 && !ld32(plate+0x7c),"chained attack did not fade through expiry");
    }
    check(!ui::counters().refusals && ui::state.scopes.empty(),"chained original attack draw refused");
    chain_capture=false;
    std::cout<<"PASS "<<named<<" retail action titles, "<<new_titles
             <<" newly localized titles fit at stock cell size\n";
}

void prove_generic_centering() {
    // The same retail 1325d0/1326a0 consumer used by a full-reveal card
    // label. Only the widget descriptor is controlled; its actual centering
    // body and every proportional advance execute from the staged source.
    target(U"Белые доспехи");
    auto c=pass(1,128,false);
    constexpr unsigned card_descriptor=plate+0x100;
    c.r[21].w[0]=card_descriptor;
    st16(card_descriptor+4,width/2);st16(card_descriptor+12,16);st32(card_descriptor+24,source);
    st8(object+31,255);
    const auto anchor=ld32(object+8);
    ui::observe(c,0x13233c);
    check(ld32(object)==translated,"generic proportional title was not published");
    auto measure=c;
    gen::center(measure,object,0);
    const auto left=ld32(ctx+88);unsigned right=left+cell;
    for(std::size_t i=0;i+1<ui::state.targets.front().ordinary.size();++i) {
        st32(ctx+36,translated+unsigned(2*i));st16(ctx+60,100);
        measure.r[16].w[0]=ctx;measure.r[17].w[0]=object;measure.r[15].w[0]=cell;
        ui::metric(measure,0x1321d4);right+=measure.r[15].w[0];
    }
    check((left+right)/2==anchor,"real retail centering did not consume the compensated title anchor");
    finish(c,anchor);
    c=pass(1,128,false);c.r[21].w[0]=card_descriptor;st8(object+31,255);st16(object+48,1);
    ui::observe(c,0x13233c);
    check(ld32(object)==translated && ld32(object+8)==anchor,"premeasured title was shifted twice");
    finish(c,anchor);
    std::cout<<"PASS generic source-bound centered label: real retail centering, measured exclusion and unwind\n";
}

void prove_original_chain() {
    target(U"Рубящий выпад");
    std::array<std::uint8_t,144> stock_template;
    std::copy_n(g_ram+template_addr,stock_template.size(),stock_template.begin());
    const auto stock=authored_route(at1_text::Mode::observe_only);
    check(stock.width==214,"JP plate width changed");
    const auto run=[&](std::u32string_view text,bool rendered) {
        target(text);
        std::copy(stock_template.begin(),stock_template.end(),g_ram+template_addr);
        const auto candidate=authored_route(at1_text::Mode::present);
        check(stock.animation==candidate.animation && stock.draws.size()==candidate.draws.size(),"original attack animation changed");
        check(candidate.width<=640 && candidate.width>=54,"invalid viewport width");
        for(std::size_t i=0;i<candidate.draws.size();++i) {
            const auto &jp=stock.draws[i],&ru=candidate.draws[i];
            const auto [left,extent]=candidate.chrome[i/2];
            check(extent==candidate.width*16 && left+extent/2==(1728+320)*16,"plate lost its original anchor");
            check(jp.source==source && ru.source==(rendered?translated:source),"wrong caption source");
            check(ru.y==jp.y && ru.alpha==jp.alpha && ru.cell==jp.cell,
                  "retail action baseline, scale or modulation changed");
            if(rendered) {
                check(ru.left>=left+27*16 && ru.right<=left+extent-27*16,"retail caption escaped the plate");
                check(extent>=ru.right-ru.left+58*16 && extent<ru.right-ru.left+60*16,"plate width not derived from both text passes");
            } else check(ru.left==jp.left && ru.right==jp.right,"unfittable name changed the stock caption");
            check((ru.left+ru.right)/2==(jp.left+jp.right)/2,"caption moved off original center");
        }
        return candidate.width;
    };
    const auto shot=run(U"Рубящий выпад",true);
    const auto short_name=run(U"Щит уз",true);
    const auto long_name=run(U"Сокрушающий клинок",true);
    check(short_name<shot && shot<long_name && long_name>stock.width,"plate width did not follow varying RU names");
    // 27 full advances, two 173/16 px advances and one final full quad.
    const auto edge=std::u32string(27,U'Ш')+U"ааб";
    check(run(edge,true)==640,"last fitting shadow should reach the right inset");
    check(run(edge+U"а",false)==stock.width,"viewport-long caption must not squeeze its font independently");
    check(run(std::u32string(60,U'Ш'),false)==stock.width,"pathological caption should preserve original plate");
    std::cout<<"PASS retail AOT plate widths "<<short_name<<'/'<<shot<<'/'<<long_name<<" vs. JP "<<stock.width
             <<", 640 px cap and "<<stock.chrome.size()<<" original visible animation ticks\n";
}
#endif

int main(int argc,char **argv) try {
    const bool catalog=argc==3;
    check(argc==2 || catalog,"expected retail ELF and optional campaign UI package");
    const auto elf=ui::read(argv[1],16u<<20);
    std::copy(elf.begin()+0x1000,elf.begin()+0x1000+0x97a6b8,g_ram+0x100000);
#ifdef CAPTION_AOT
    if(catalog) {
        prove_action_catalog(argv[2],elf);
        return 0;
    }
#else
    check(!catalog,"campaign action catalog requires retail selectors");
#endif
    check(ld32(0x6e7d60)==source && ld32(0x6e7d64)==source,"retail action row");
    ui::state.configured=true;ui::state.mode=at1_text::Mode::present;ui::state.proportional=true;ui::state.base=translated;
    ui::Target row;row.source=source;row.pointer=translated;row.original.assign(g_ram+source,g_ram+source+17);
    ui::state.targets.push_back(std::move(row));ui::state.static_sources.emplace_back(source,0);
    ui::state.static_blob_offsets.emplace_back(0,0);

#ifdef CAPTION_AOT
    prove_original_chain();
#endif
    target(U"Рубящий выпад");
    ui::state.mode=at1_text::Mode::present;
    auto c=pass(1,87);const auto x=ld32(object+8);
    ui::observe(c,0x13233c);
    check(ld32(object)==source && ld32(object+8)==x && ui::state.scopes.empty(),"mismatched chrome must refuse RU caption");
    c=pass(1,87,true,ui::attack_caption_layout(ui::state.targets.front()).plate_width);
    st16(object+176,80);
    ui::observe(c,0x13233c);
    check(ld32(object)==source && ld32(object+8)==x && ui::state.scopes.empty(),"nonuniform global scale must refuse RU caption");
    ui::state.mode=at1_text::Mode::observe_only;
    target(U"Рубящий выпад");
    c=pass(1,128);ui::observe(c,0x13233c);
    check(ld32(object)==source && ld32(object+8)==x && ld16(object+22)==cell,"JP draw changed");
    ui::state.mode=at1_text::Mode::present;
    c=pass(1,128,false);ui::observe(c,0x13233c);
    check(ld32(object)==translated && ld32(object+8)==x && ld16(object+22)==cell,"foreign type-16 owner changed");
    finish(c,x);
#ifdef CAPTION_AOT
    prove_generic_centering();
#endif
    std::cout<<"PASS source-bound attack caption placement, fade/shadow, long-name bound, JP and foreign owner\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
