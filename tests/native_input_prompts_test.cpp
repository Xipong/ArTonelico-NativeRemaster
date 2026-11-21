// Focused CPU-only runner. Reuse the real UI harness's RAM/native helpers,
// without executing its unrelated translation campaign or changing its owner.
#define main unused_full_ui_main
#include "native_ui_text_test.cpp"
#undef main
void prompt_witness_dispatch(Cpu &,unsigned);
void prompt_witness_publish(Cpu &);
void prompt_source_witness(Cpu &c,unsigned source) {
    constexpr unsigned root=0x1600000;
    const unsigned holder=source==0xa36928||source==0xa2d550?root+1524:source==0xa36970?root:
        source==0xa41608?root+97916:source==0xa3b620?root+4428:source==0xa3b8d0?root+3820:
        source==0xa5f980||source==0xa5fa18?root+59808:root+73448;
    std::fill(g_ram+root,g_ram+root+0x20000,0);
    baseline(c);c.r[4].w[0]=root;c.r[16].w[0]=root;c.r[17].w[0]=root;c.r[18].w[0]=root;
    bool boundary=false;
    try{prompt_witness_dispatch(c,source);}catch(const std::runtime_error &e){boundary=std::string(e.what()).starts_with("EXPECTED prompt boundary ");if(!boundary)throw;}
    check(boundary && ld32(holder+104)==source && ld16(holder+4)==12 && ld8(holder+17)==1,"actual retail prompt producer/setter did not select/activate exact source");
    baseline(c);c.r[16].w[0]=holder;boundary=false;
    try{prompt_witness_publish(c);}catch(const std::runtime_error &e){boundary=std::string(e.what())=="EXPECTED prompt boundary 002c55c8";if(!boundary)throw;}
    check(boundary && ld32(0x418548)==source && ld16(0x418530+12)==15,"native source did not reach bitmap-text widget");
    baseline(c);c.r[4].w[0]=0x418530;c.r[5].w[0]=object_address;call_native(c,0x116510);
    check(ld32(object_address)==source,"native widget-to-text constructor lost retail identity");
    auto layouts=ps2::at1_input_prompts::counters().layouts;baseline(c);c.r[4].w[0]=object_address;call_native(c,0x132af0);
    check(ps2::at1_input_prompts::counters().layouts==layouts+1 && ld16(object_address+48)>0,"new source missing native measure scope");
    std::cout<<"PROMPT_PRODUCER source="<<std::hex<<source<<std::dec<<" setter_widget_text_measure=PASS; bounded original consumer, not whole-menu execution\n";
}
int main(int argc,char **argv) {try {
    check(argc==3,"ELF PACKAGE");auto elf=at1_text::read_file(argv[1],16u<<20);
    auto ph=at1_text::word(elf,28);auto count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i){auto off=ph+32*i;if(at1_text::word(elf,off)!=1)continue;
        auto file=at1_text::word(elf,off+4),va=at1_text::word(elf,off+8),n=at1_text::word(elf,off+16);
        check(va+n<=kRamSize&&file+n<=elf.size(),"ELF prompt fixture span");std::copy(elf.begin()+file,elf.begin()+file+n,g_ram+va);}
    at1_text::NativeFontConfig font;std::string why;
    check(ui::configure(argv[2],elf,Mode::observe_only,font,why),why.c_str());
    ui::state.mode=Mode::present;
    for(auto ch:ui::state.glyphs){auto pair=translated_glyph_cp932(ch);ui::state.metrics.emplace_back(pair,NativeGlyphMetrics{ch==' '?5:10,ch==' '?0:10});}
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);check(ui::publish(0xe00000,why),why.c_str());
    Cpu c{};native_input_prompt_checks(c);
    std::cout<<"PASS focused prompt contexts; original native measure/control draw, source-bound producer witnesses; NOT game/GPU/visible-input acceptance\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"PROMPT FAIL: "<<e.what()<<"\n";return 1;}}
