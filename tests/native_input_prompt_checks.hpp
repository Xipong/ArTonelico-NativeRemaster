// Included by the existing real-AOT UI harness after its shared RAM helpers.
#include "native_input_prompt_context_checks.hpp"
void native_input_prompt_checks(Cpu &c) {
    namespace ip=ps2::at1_input_prompts;
    auto saved_mode=ui::state.mode;ui::state.mode=Mode::observe_only;
    std::array<ip::Label,2> keys{{{ip::Mark::keycap,"ENTER"},{ip::Mark::keycap,"ESC"}}};
    ip::publish_bindings(keys);ip::accepted_input(ip::Device::keyboard_mouse);
    constexpr unsigned source=0xa368e0,context=0x1740000,consumed=0x1760000;
    const auto source_bytes=std::vector<unsigned char>(g_ram+source,g_ram+source+71);
    fresh(c,source);c.r[4].w[0]=object_address;call_native(c,0x132af0);
    std::vector<unsigned char> geometry(g_ram+object_address+48,g_ram+object_address+174);
    auto begin_layout=[&]{
        baseline(c);c.r[5].w[0]=object_address;
        ip::observe(c,0x13233c,source);c.r[29].w[0]-=2160;
    };
    auto end_layout=[&]{c.r[16].w[0]=object_address;ip::observe(c,0x1324fc);};
    auto draw=[&](unsigned id){
        std::fill(g_ram+context,g_ram+context+2200,0);
        const std::string tag=id?"IM01":"IM00";
        auto *tok=std::search(g_ram+source,g_ram+source+71,tag.begin(),tag.end());check(tok<g_ram+source+71,"source prompt token not found");
        st32(context+36,unsigned(tok-g_ram));st16(context+60,100);st16(context+62,100);
        st32(context+48,7);st32(context+52,2);st16(object_address+26,16);st16(object_address+28,8);
        st32(packet_context,packets);st32(packet_context+4,packets);st32(packet_context+48,0);st32(context+2096,0);st32(0xc265dc,128);
        c.r[4].w[0]=packet_context;c.r[5].w[0]=context;c.r[6].w[0]=object_address;c.r[7].w[0]=consumed;c.r[8].w[0]=0;
        const auto before=ip::counters().replacements;call_native(c,0x133128);
        check(ip::counters().replacements==before+1,"native prompt stayed old sprite");
        check(ld32(context+16)==336 && ld32(context+48)==7 && ld32(context+52)==2 && ld32(consumed)==4,"prompt native advance/count/consume changed");
        const auto bytes=ld32(packet_context)-packets;check(bytes>16 && bytes<8192,"prompt packet size");
        auto tag0=ld64(packets);check(((tag0>>58)&3)==1 && (tag0>>60)==4 && ld64(packets+8)==0x5510 && ld64(packets+16)==0x146,"not native untextured sprite REGLIST");
        return std::vector<unsigned char>(g_ram+packets,g_ram+packets+bytes);
    };
    begin_layout();auto enter=draw(0);
    ip::accepted_input(ip::Device::playstation);auto frozen=draw(0);
    check(enter==frozen,"device changed halfway through one draw/layout scope");end_layout();
    begin_layout();auto cross=draw(0),circle=draw(1);end_layout();
    check(cross!=enter && cross!=circle,"gamepad symbols/dynamic draw did not change");
    ip::accepted_input(ip::Device::xbox);begin_layout();auto a=draw(0),b=draw(1);end_layout();
    check(a!=cross && a!=b,"Xbox action legends did not reach native draw");
    ip::accepted_input(ip::Device::keyboard_mouse);keys[0].text="Q";ip::publish_bindings(keys);
    begin_layout();auto q=draw(0);end_layout();check(q!=enter,"custom mapped key left stale Enter icon");
    check(std::equal(geometry.begin(),geometry.end(),g_ram+object_address+48),"prompt draw altered measured line geometry");
    // A real translated owner may explicitly supply the original identity. No
    // C-string content aliasing is used for the ordinary JP source path.
    auto &target=*std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[](auto &t){return t.source==source;});
    ui::state.mode=Mode::present;fresh(c,source);baseline(c);c.r[5].w[0]=object_address;
    ui::observe(c,0x13233c);check(ui::prompt_source_identity(c,0x13233c)==source && ld32(object_address)==target.pointer,"translated prompt source owner lost identity");
    ip::observe(c,0x13233c,ui::prompt_source_identity(c,0x13233c));c.r[29].w[0]-=2160;
    check(ip::counters().layouts>0,"translated source prompt scope absent");end_layout();ui::observe(c,0x1324fc);
    check(ld32(object_address)==source,"translated prompt original source not restored");
    ui::state.mode=Mode::observe_only;
    std::copy(source_bytes.begin(),source_bytes.end(),g_ram+0x1770000);fresh(c,0x1770000);baseline(c);c.r[5].w[0]=object_address;
    const auto layouts=ip::counters().layouts;ip::observe(c,0x13233c,0x1770000);check(ip::counters().layouts==layouts,"copied bytes inherited prompt identity");
    // Same native help/settings menu handler that consumes the prompt's actions.
    // Host harness supplies its REAL production mapping masks when integrated.
    std::vector<std::uint16_t> masks{8192,16384};
    if(const char *path=std::getenv("AT1_INPUT_MASKS")){
        std::ifstream f(path,std::ios::binary);masks.clear();std::uint16_t value;
        while(f.read(reinterpret_cast<char*>(&value),2))masks.push_back(value);
        check(masks.size()==7,"SDL consequence mask receipt size");
    }
    for(auto mask:masks){
        constexpr unsigned menu=0x1600000;std::fill(g_ram+menu,g_ram+menu+1200,0);
        st16(menu+1036,0x700);st8(menu,2);st32(0xadea30,mask);
        baseline(c);c.r[4].w[0]=menu;call_native(c,0x11e830);
        check(c.r[2].w[0]==(mask==8192?1u:2u),"actual native menu confirm/cancel consequence reversed");
    }
    // Capacity routes to the original flush owner; completion/state is a
    // controlled boundary here, not a claim of actual GS queue submission.
    fresh(c,source);ip::accepted_input(ip::Device::keyboard_mouse);begin_layout();
    const char tag[]="IM00";auto tok=std::search(g_ram+source,g_ram+source+71,tag,tag+4);
    st32(context+36,unsigned(tok-g_ram));st32(context+16,0);st32(packet_context,packets);st32(packet_context+48,511);
    c.r[17].w[0]=context;c.r[20].w[0]=object_address;c.r[23].w[0]=0x413430;c.r[22].w[0]=packet_context;
    c.r[29].w[0]-=336; // authentic control-dispatcher frame inside the draw frame
    c.r[19].w[0]=0;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x80000000;
    check(ip::observe(c,0x133400) && c.pc==0x10694c && ld32(packet_context)==packets,"prompt queue capacity bypass");
    st32(packet_context+48,0);st32(packet_context,packets+8192);st32(packet_context+4,packets+8192);c.r[2].d[0]=0;
    check(ip::observe(c,0x133400) && c.pc==0x13342c && ld32(packet_context)>packets+8192,"native flush continuation/register restoration");c.r[29].w[0]+=336;end_layout();
    if(const char *folder=std::getenv("AT1_PROMPT_PACKETS")){
        const std::pair<const char*,const std::vector<unsigned char>*> rows[]={{"enter",&enter},{"ps-cross",&cross},{"ps-circle",&circle},{"xbox-a",&a},{"xbox-b",&b},{"custom-q",&q}};
        for(auto [name,bytes]:rows){std::ofstream f(std::filesystem::path(folder)/(std::string(name)+".gif-packet"),std::ios::binary);f.write(reinterpret_cast<const char*>(bytes->data()),bytes->size());}
    }
    native_input_prompt_context_checks(c);
    ui::state.mode=saved_mode;
    std::cout<<"INPUT_PROMPTS JP_actual_source=00a368e0 IM00_IM01_native_draw=PASS layout_frozen=PASS dynamic_PS_Xbox_custom=PASS native_menu_consequence_masks="<<masks.size()<<" flush_continuation_controlled=PASS; NOT actual GS/game visual acceptance\n";
}
