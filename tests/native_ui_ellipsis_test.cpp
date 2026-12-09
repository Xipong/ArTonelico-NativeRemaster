// Actual UI/choice package consumers and ELF/AOT text routines. The font
// boundary supplies deterministic metrics: this is NOT another GDI/art proof.
#define main original_ui_contract_main
#include "native_ui_text_test.cpp"
#undef main
#include "retail_story_source.hpp"

namespace ps2::at1_text::font_backend {
bool rasterize(char32_t ch,const NativeFontConfig&,Tile &tile,std::string &error,
               NativeGlyphMetrics *metrics,int pen_inset) {
    check(translated_glyph_cp932(ch)!=0 && pen_inset==1,"unexpected font boundary");
    error.clear();tile.fill(ch==U' '?0:1);
    if(metrics)*metrics={ch==U'№'?22:ch==U'…'?20:ch==U' '?5:10,ch==U' '?0:10};
    return true;
}
}

void immutable_call(Cpu &c,unsigned pc) {
    auto before=c;Bytes ram(g_ram,g_ram+kRamSize);
    check(!at1_text::observe(c,pc),"observe fallthrough");
    check(!std::memcmp(&before,&c,sizeof c) && std::equal(ram.begin(),ram.end(),g_ram),"observe/no-change contract");
}
void native_label(Cpu &c,const ui::Target &t,unsigned pointer,unsigned glyphs,bool owned,unsigned width=0) {
    fresh(c,pointer);auto metrics=ui::stats.metric_advances;
    call_native(c,0x132af0);
    check(ui::stats.metric_advances==metrics+(owned?glyphs:0),"native UI measure missed owned punctuation");
    check(ld32(object_address)==pointer && ui::state.scopes.empty(),"UI measure pointer/scope restoration");
    if(!width && owned && glyphs==3)width=2*(352u*10/24)+352u*20/24;
    if(width)check(ld16(object_address+170)==width,"owned punctuation advance not used in measured width");
    prepare_cache(t);c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
    metrics=ui::stats.metric_advances;call_native(c,0x13233c);
    check(ui::stats.metric_advances==metrics+(owned?glyphs:0),"native UI draw missed owned punctuation");
    check(ld32(packet_context)>packets && ld32(object_address)==pointer && ui::state.scopes.empty(),"UI draw packet/pointer/scope");
    // Original two-byte counter, fast-forward and completion routines consume
    // the actual translated string, never an authored-character approximation.
    baseline(c);c.r[4].w[0]=t.pointer;call_native(c,0x1326a0);
    check(c.r[2].w[0]==glyphs,"ellipsis expanded native glyph count");
    fresh(c,t.pointer);st8(object_address+31,0);c.r[4].w[0]=object_address;call_native(c,0x132510);
    check(ld8(object_address+31)==glyphs,"ellipsis fast-forward count");
    c.r[4].w[0]=object_address;call_native(c,0x132584);check(c.r[2].w[0]==2,"ellipsis completion");
}
int main(int argc,char **argv) {try {
    check(argc==5,"ELF UI_PACKAGE CHOICE_PACKAGE RPK");
    auto elf=at1_text::read_file(argv[1],16u<<20);
    auto ph=at1_text::word(elf,28);auto count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i) {
        auto at=ph+32*i;if(at1_text::word(elf,at)!=1)continue;
        auto off=at1_text::word(elf,at+4),va=at1_text::word(elf,at+8),n=at1_text::word(elf,at+16);
        check(va+n<=kRamSize && off+n<=elf.size(),"ELF span");
        std::copy(elf.begin()+off,elf.begin()+off+n,g_ram+va);
    }
    NativeFontConfig font; font.proportional=true;std::string why;
    check(retail_story_fixture::configure(argv[3],argv[1],argv[4],Mode::observe_only,font,why),why.c_str());
    check(config.targets.size()==8 && config.virtual_ascii,"eight native choice targets");
    // Core source/package admission above is real; only presentation font/heap
    // boundaries are controlled. UI's production configure/prewarm path runs.
    config.mode=Mode::present;config.proportional=true;
    for(auto &m:config.metrics)m={10,10};config.metrics[kEllipsisIndex]={20,10};
    check(ui::configure(argv[2],elf,Mode::present,font,why),why.c_str());
    check(ps2::at1_text::translated_glyph_scalar(0xf0a0)==U'…' && ps2::at1_text::translated_glyph_scalar(0xf0a1)==U'№' && !ps2::at1_text::translated_glyph_scalar(0x8163) && !ps2::at1_text::translated_glyph_scalar(0xf0a2),"private/original/unknown scalar domain");
    auto metric=std::find_if(ui::state.metrics.begin(),ui::state.metrics.end(),[](auto &m){return m.first==0xf0a0;});
    check(metric!=ui::state.metrics.end() && metric->second.advance==20,"production UI ellipsis prewarm/key");
    metric=std::find_if(ui::state.metrics.begin(),ui::state.metrics.end(),[](auto &m){return m.first==0xf0a1;});
    check(metric!=ui::state.metrics.end() && metric->second.advance==22,"production external numero prewarm/key");
    config.guest_blob=0xe00000;std::copy(config.blob.begin(),config.blob.end(),g_ram+config.guest_blob);
    check(ui::publish(config.guest_blob+ui::state.pool_offset,why),why.c_str());
    Cpu c{};
    for(unsigned i=0;i<3;++i)native_label(c,ui::state.targets[i],ui::state.targets[i].source,3,true);
    auto &templ=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.format;});
    check(std::find(templ.controls.begin(),templ.controls.end(),"%s")!=templ.controls.end(),"format token lost");
    fresh(c,templ.source);immutable_call(c,0x132af0);
    auto &controls=ui::state.targets.back();
    check(std::find(controls.controls.begin(),controls.controls.end(),"CR")!=controls.controls.end() &&
          std::any_of(controls.controls.begin(),controls.controls.end(),[](auto &s){return s.starts_with("IM");}),"CR/IM tokens lost");
    fresh(c,controls.source);auto advances=ui::stats.metric_advances;call_native(c,0x132af0);
    check(ui::stats.metric_advances==advances+4 && ld32(object_address)==controls.source && ui::state.scopes.empty(),"native IM/CR ellipsis measure");
    fresh(c,ui::state.targets[0].source);ui::state.mode=Mode::observe_only;immutable_call(c,0x132af0);ui::state.mode=Mode::present;

    constexpr unsigned desc=0x1400000,raw=0x1000000,records=0x1500000;
    unsigned protected_choices=0;
    for(const auto &[event,source]:config.events) {
    std::copy(source.evd.begin(),source.evd.end(),g_ram+raw);
    baseline(c);c.r[4].w[0]=event;c.r[5].w[0]=desc;c.r[6].w[0]=raw;
    immutable_call(c,0x195d74);
    st32(desc,std::uint32_t(source.records.size()));st32(desc+4,records);
    for(unsigned i=0;i<source.records.size();++i) {
        const auto &r=source.records[i];auto p=records+i*24;
        st16(p,std::uint16_t(r.h[0]));st32(p+4,r.h[1]);st32(p+8,r.h[2]);st32(p+12,r.h[3]);
        st16(p+16,std::uint16_t(r.h[4]));st8(p+18,std::uint8_t(r.h[4]>>16));st32(p+20,raw+r.offset);
    }
    st32(desc+8,raw+source.vm[0]);st32(desc+12,raw+source.vm[1]);st16(desc+0x330,std::uint16_t(source.choice_counts.size()));
    for(auto &v:source.choices)st32(desc+16+v.group*40+v.option*4,raw+v.offset);
    for(unsigned g=0;g<source.choice_counts.size();++g)st32(desc+16+g*40+source.choice_counts[g]*4,0);
    c.r[29].w[0]-=304;c.r[18].w[0]=desc;c.r[16].w[0]=raw;immutable_call(c,0x196014);
    check(std::any_of(active.begin(),active.end(),[&](auto &v){return v.used&&v.event==event;}),"choice descriptor not authenticated");
    Bytes desc_before(g_ram+desc,g_ram+desc+1111),evd_before(g_ram+raw,g_ram+raw+source.evd.size());
    baseline(c);c.r[4].w[0]=desc;c.r[5].w[0]=0;
    config.mode=Mode::observe_only;immutable_call(c,0x18bdd0);config.mode=Mode::present;
    check(!at1_text::observe(c,0x18bdd0),"choice producer fallthrough");
    for(auto index:source.choice_targets) {
        const auto &t=config.targets[index];
        const auto pointer=ld32(desc+16+t.group()*40+t.option()*4);
        check(pointer==config.guest_blob+t.blob_offset,"native choice pointer identity");
        auto it=std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[&](auto &v){return v.live && v.external && v.pointer==pointer;});
        check(it!=ui::state.targets.end(),"choice not admitted by UI");
        if(t.literal) {
            const auto literals=t.literal.wire_prefix()/2+t.literal.wire_suffix()/2;
            const auto glyphs=unsigned(7+literals); // Номер, space, №, immutable edge
            native_label(c,*it,pointer,glyphs,true,(glyphs-2)*(352u*10/24)+352u*5/24+352u*22/24);
            ++protected_choices;
        } else native_label(c,*it,pointer,3,true);
        // Permit only the authored choice text-pointer writes.
        auto at=16+t.group()*40+t.option()*4;
        std::copy_n(g_ram+desc+at,4,desc_before.begin()+at);
    }
    check(std::equal(desc_before.begin(),desc_before.end(),g_ram+desc) && std::equal(evd_before.begin(),evd_before.end(),g_ram+raw),"choice options/NULL/result/VM/source bytes changed");
    baseline(c);c.r[4].w[0]=999;c.r[5].w[0]=desc;c.r[6].w[0]=raw;immutable_call(c,0x195d74);
    check(std::none_of(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.external && t.live;}),"expired choice generation survived");
    }
    check(stats.substitutions==8 && ui::stats.external_bindings==8 && protected_choices==5,"generation-bound EVD choices not published");
    for(const auto &t:config.targets)if(t.literal) {
        auto wrong=t.replacement;
        if(t.literal.prefix)wrong[1]^=1;else wrong[wrong.size()-2]^=1;
        std::copy(t.original.begin(),t.original.end(),g_ram+0x1750000);
        std::copy(wrong.begin(),wrong.end(),g_ram+0x1770000);
        check(!ui::bind_external(999,0x1750000,t.original,0x1770000,wrong,why) && why.find("protected choice literal edge")!=std::string::npos,
              "external bridge accepted changed literal despite exact RAM readback");
    }
    // Japanese 8163 is still an original/native key, not a western tile/metric.
    const Bytes original={0x81,0x63,0};
    std::copy(original.begin(),original.end(),g_ram+0x1750000);std::copy(original.begin(),original.end(),g_ram+0x1770000);
    check(ui::bind_external(1000,0x1750000,original,0x1770000,original,why),why.c_str());
    const auto &jp=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.external && t.live;});
    native_label(c,jp,jp.source,1,false);ui::unbind_external(1000);
    const Bytes unknown={0xf0,0xa3,0};std::copy(unknown.begin(),unknown.end(),g_ram+0x1770000);
    check(!ui::bind_external(1001,0x1750000,original,0x1770000,unknown,why) && why.find("UI glyph absent")!=std::string::npos,"unknown private glyph admitted");
    const Bytes join={0x81,0x63,0xf0,0xa2,0x81,0x63,0};
    std::copy(join.begin(),join.end(),g_ram+0x1770000);
    check(!ui::bind_external(1002,0x1750000,original,0x1770000,join,why) && why.find("UI nonbreaking space")!=std::string::npos,
          "external choice accepted static-only authoring metadata");
    std::cout<<"PASS UI_start_middle_end=3 EVD_choices=8 protected_literal_choices=5 production_prewarm=PASS native_measure_draw_count_fastforward_completion=PASS IM_CR_printf=PASS original8163=PASS unknown_refusal=PASS generation_expiry=PASS observe_inert=PASS; controlled font/cache/heap, no game/GDI/GS\n";
    return 0;
} catch(const std::exception &e){std::cerr<<"ELLIPSIS FAIL: "<<e.what()<<"\n";return 1;}}
