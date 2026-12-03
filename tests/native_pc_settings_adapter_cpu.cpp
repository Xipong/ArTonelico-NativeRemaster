#include "../native/at1_system_menu.cpp"
#include <cassert>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

std::uint64_t frame_count(){return 10;}
std::uint64_t frames_run(){return 10;}
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
}
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
int main() {
    using namespace ps2;namespace menu=ps2::at1_system_menu;
    constexpr unsigned owner=0x1800000,bytes=1600,h=owner+bytes;
    menu::PageBinding binding{};binding.owner_bytes=bytes;binding.wrapper_return_offset=1584;
    binding.wrapper_caller=0x1234;binding.prepare_continuation=0x5678;binding.global_pointer=0xa7ea70;binding.selected_offset=20;binding.rows_offset=22;
    binding.pc_origin_x=179;
    // Fixture supplies the same dimensions/alias relationship as retail.
    constexpr unsigned arts[]{0x1000,0x1100,0x1200,0x1300,0x1300};
    for(unsigned i=0;i<5;++i)ps2::store(binding.pc_chrome.data()+48*i,arts[i]);
    for(unsigned i=0;i<4;++i)for(unsigned n=0;n<(i<3?9u:1u);++n) {
        const auto a=arts[i]+20*n;
        st16(a+2,111); st16(a+6,222); // independent source U coordinates
        st16(a+10,std::array{4,20,8,16}[i]); st16(a+12,20);
    }
    const auto originals=std::vector(g_ram+arts[0],g_ram+arts[3]+20);
    auto put32=[](unsigned p,unsigned v){std::memcpy(g_ram+p,&v,4);};
    auto put64=[](unsigned p,std::uint64_t v){std::memcpy(g_ram+p,&v,8);};
    put32(h,menu::magic);put32(h+4,owner);put32(h+8,h+menu::extra_bytes);put32(h+12,2);
    put32(owner,h+menu::child_offset);
    menu::create_child(h,binding);
    put64(h+40,binding.wrapper_caller);put64(owner+binding.wrapper_return_offset,binding.wrapper_caller);
    Cpu c{};c.r[17].d[0]=owner;c.r[29].d[0]=owner-32;c.r[31].d[0]=binding.prepare_continuation;c.r[28].d[0]=binding.global_pointer;
    menu::HostView host;host.available=true;host.width=1280;host.height=720;host.fullscreen=true;host.fps=120;
    auto line=[](unsigned index){
        std::string result;
        const auto address=menu::string_address(h,index);
        assert(menu::read_pc_source(address,result));
        return result;
    };
    std::vector<menu::HostView> views{host};
    host.fps=0;host.desktop_width=2560;host.desktop_height=1440;views.push_back(host);
    auto windowed=host;windowed.fullscreen=false;views.push_back(windowed);
    auto more=host;more.advanced=true;more.cursor=0;views.push_back(more);
    more.cursor=200;more.present_mode=3;more.frame_latency=8;more.interpolation_hz=240;views.push_back(more);
    auto walls=more;walls.audio=walls.packs=walls.packs_available=walls.walls_available=true;views.push_back(walls);
    walls.next_installed_walls=walls.walls_pending=true;views.push_back(walls);
    auto audio=host;audio.audio=true;audio.audio_mode=1;audio.audio_background=1;views.push_back(audio);
    audio.audio_levels=true;views.push_back(audio);
    audio.soundtrack_available=true;views.push_back(audio);
    audio.next_installed_soundtrack=audio.soundtrack_pending=true;views.push_back(audio);
    auto display=host;display.advanced=display.audio=true;display.next_widescreen=true;
    display.aspect_pending=true;display.render_percent=150;views.push_back(display);
    display.save_for_restart=true;views.push_back(display);
    g_ram[owner+20]=5;menu::host_publish(display);menu::decorate_page(c,binding);
    assert(line(6)=="> Save for restart" && line(8)=="Applies on next launch");
    display.save_for_restart=false;display.unchanged=true;views.push_back(display);
    menu::host_publish(display);menu::decorate_page(c,binding);
    assert(line(6)=="> Back to basic" && line(7).empty()); // The * stays as next-boot information, not a dirty bit.
    auto preview=host;preview.preview=true;views.push_back(preview);
    preview.recovery=true;views.push_back(preview);
    std::snprintf(preview.note.data(),preview.note.size(),"REVERT FAILED: source fixture refused");views.push_back(preview);
    for(const auto &candidate:views)for(unsigned selected=0;selected<at1::pc_settings::layout(candidate).count;++selected) {
        g_ram[owner+20]=selected;menu::host_publish(candidate);
        const Cpu cpu=c;const auto before=std::vector<std::uint8_t>(g_ram+owner,g_ram+h+menu::extra_bytes);
        menu::decorate_page(c,binding);assert(!std::memcmp(&c,&cpu,sizeof c));
        const auto expected=at1::pc_settings::build(candidate,selected);
        for(unsigned i=0;i<7;++i)assert(line(i+1)==expected.rows[i].substr(0,30));
        const auto note=line(8);
        assert(note==expected.note.substr(0,30));
        const auto chrome=h+menu::child_offset;
        const auto accent=chrome+8*48, left=chrome+17*48, right=chrome+18*48;
        const auto half=[](unsigned p){return ps2::ld16(p);};
        assert(half(accent+4)==56+selected*6 && half(accent+6)==27+selected*38 && half(accent+8)==0);
        const auto layout=at1::pc_settings::layout(candidate);
        assert(ld16(owner+binding.rows_offset)==layout.count);
        for(unsigned i=0;i<7;++i)assert(half(chrome+i*48+8)==(i<layout.count?0:0xffff));
        const auto cmd=layout.actions[selected];using C=menu::Command;
        const bool adjust=!candidate.preview&&!candidate.recovery&&
            (cmd==C::fullscreen||cmd==C::render_percent||cmd==C::fps||cmd==C::interpolation_hz||
             (cmd==C::resolution&&!candidate.fullscreen)||cmd==C::aspect||cmd==C::cursor||cmd==C::language||
              cmd==C::audio_output||cmd==C::background_audio||cmd==C::soundtrack||cmd==C::wall_textures);
        assert(half(left+8)==(adjust?0:0xffff) && half(right+8)==half(left+8));
        assert(half(left+4)+21==half(accent+4) && half(right+4)==half(accent+4)+326);
        // The private source and the native Cyrillic compositor must agree.
        for(unsigned i=1;i<=8;++i) {
            if(i!=8 && i>layout.count)continue;
            std::u32string ru;assert(at1::pc_settings::russian_line(i,i==8?note:line(i),ru));
            assert(ru.size()<=menu::line_glyphs);
        }
        for(unsigned i=0;i<before.size();++i) {
            const auto p=owner+i;
            const auto in_string=p>=h+menu::strings_offset && p<h+menu::strings_offset+9*menu::string_bytes;
            const auto moving=[&](unsigned a){return a+4<=p && p<a+10;};
            const bool visibility=p>=chrome && p<chrome+17*48 && (p-chrome)%48>=8 && (p-chrome)%48<10;
            if(p!=owner+binding.rows_offset && p!=owner+binding.rows_offset+1 && !visibility && !in_string && !moving(accent) && !moving(left) && !moving(right))
                assert(g_ram[p]==before[i]);
        }
    }
    host.advanced=host.audio=true;g_ram[owner+20]=3;menu::host_publish(host);menu::decorate_page(c,binding);
    assert(line(4)=="> Present cap: Unlimited");
    std::u32string translated;assert(at1::pc_settings::russian_line(4,line(4),translated) && translated==U"> Лимит FPS: выкл.");
    put64(h+24,4);menu::decorate_page(c,binding);assert(line(8)=="Waiting for host...");
    assert(ld16(h+menu::child_offset+17*48+8)==0xffff);
    put64(h+24,0);std::snprintf(host.note.data(),host.note.size(),"REVERT FAILED: error");
    menu::host_publish(host);menu::decorate_page(c,binding);assert(line(8)=="REVERT FAILED: error");
    const auto chrome=h+menu::child_offset;
    g_ram[owner+20]=2;host.widescreen=true;menu::host_publish(host);menu::decorate_page(c,binding);
    // Wide fits long values with more space and a shallower staircase.
    // The chrome and its bezel still share the same source position and width.
    for(unsigned i=0;i<7;++i) {
        assert(ld16(chrome+i*48+4)==43+4*i && ld32(chrome+i*48+16)==384);
        assert(ld16(chrome+(9+i)*48+4)==43+4*i && ld32(chrome+(9+i)*48+16)==384);
    }
    assert(ld16(chrome+7*48+4)==67 && ld16(chrome+7*48+6)==302 && ld32(chrome+7*48+16)==384);
    assert(ld16(chrome+16*48+8)==0xffff); // no source frame bytes in this fixture
    assert(ld16(chrome+8*48+4)==51 && ld32(chrome+8*48+16)==384);
    assert(ld16(chrome+17*48+4)==31 && ld16(chrome+18*48+4)==439);
    const auto title=h+menu::child_text_offset;
    assert(ld16(title+4)==53 && ld16(title+6)==4 && ld32(title+20)==14);
    assert(ld16(title+48+4)==53 && ld16(title+48+6)==33 && ld32(title+48+20)==14);
    assert(ld16(title+2*48+4)==57 && ld16(title+3*48+4)==61);
    for(const auto &[slot,art]:std::array<std::pair<unsigned,unsigned>,5>{{{0,0},{8,1},{9,2},{17,3},{18,4}}})
        assert(ld32(chrome+slot*48)==arts[art]);
    assert(std::equal(originals.begin(),originals.end(),g_ram+arts[0]));
    host.widescreen=false;menu::host_publish(host);menu::decorate_page(c,binding);
    assert(ld16(chrome+4)==56 && ld32(chrome+16)==322);
    assert(ld32(chrome)==arts[0] && ld32(chrome+17*48)==arts[3] && ld16(title+4)==ld16(title+48+4));
    binding.widget_bytes=47*48;
    menu::string(h,9,"  PC settings");
    g_ram[owner+20]=6;put32(h+12,1);menu::decorate_page(c,binding);
    const auto button=h+menu::root_offset+binding.widget_bytes;
    assert(ld32(button)==arts[1] && ld16(button+8)==0);
    assert(ld32(button+16)==132 && ld32(button+20)==26 && line(9)=="  PC settings");
    g_ram[owner+20]=5;menu::decorate_page(c,binding);
    assert(ld32(button)==arts[0] && ld16(button+8)==0 && line(9)=="  PC settings");
    g_ram[owner+20]=6;menu::decorate_page(c,binding);
    const auto before=std::vector<std::uint8_t>(g_ram+h,g_ram+h+menu::extra_bytes);
    c.r[31].d[0]^=4;menu::decorate_page(c,binding);assert(std::equal(before.begin(),before.end(),g_ram+h));

    // Selecting the appended PC entry still prepares the six retail rows.
    // None is selected: hide every original highlight and arrow natively,
    // while updating the original labels/meters and preserving the PC entry.
    menu::Binding values{};
    values.continuation=binding.prepare_continuation;values.global_pointer=binding.global_pointer;
    values.owner_bytes=bytes;values.caller_stack_bytes=32;values.selected_offset=binding.selected_offset;
    values.widgets=0x4000;values.widget_bytes=47*48;values.settings=0x5000;
    values.selection_table=0x5100;values.arrow_table=0x5200;values.instruction_budget=205;
    values.layout.selection={0,1,2,3,4,5};values.layout.arrows={6,8,10,12,14,16};
    values.layout.choices={18*48,19*48,20*48};
    values.layout.meters={{{4,21*48,7,21*48+4,21*48+8,21*48+10,21*48+12},
                          {3,22*48,9,22*48+4,22*48+8,22*48+10,22*48+12}}};
    values.layout.modes={23*48,24*48};values.layout.stride=48;
    values.layout.visibility_offset=8;values.layout.extent=250;values.layout.divisor=100;
    values.layout.knob_bias=-5;
    for(unsigned i=0;i<6;++i){st32(values.selection_table+4*i,values.layout.selection[i]);st32(values.arrow_table+4*i,values.layout.arrows[i]);}
    for(unsigned i=0;i<3;++i){
        values.choice_tables[i]=0x5300+8*i;values.choice_sources[i]={0x6000+8*i,0x6004+8*i};
        for(unsigned n=0;n<2;++n)st32(values.choice_tables[i]+4*n,values.choice_sources[i][n]);
        st8(values.settings+i,i&1);
    }
    st8(values.settings+3,75);st8(values.settings+4,50);st8(values.settings+5,2);
    put32(owner,h+menu::root_offset);
    const auto entry=h+menu::root_offset+49*48;
    const auto entry_before=std::vector(g_ram+entry,g_ram+entry+48);
    const auto template_before=std::vector(g_ram+values.widgets,g_ram+values.widgets+values.widget_bytes);
    Cpu prep{};prep.r[4].d[0]=owner;prep.r[29].d[0]=owner-32;
    prep.r[31].d[0]=values.continuation;prep.r[28].d[0]=values.global_pointer;
    prep.budget=values.instruction_budget-1;
    assert(menu::prepare_page(prep,values,binding));
    assert(prep.pc==values.continuation && prep.budget==0);
    for(unsigned i=0;i<18;++i)assert(ld16(h+menu::root_offset+i*48+8)==0xffff);
    for(unsigned i=0;i<3;++i)assert(ld32(h+menu::root_offset+values.layout.choices[i])==values.choice_sources[i][i&1]);
    assert(ld32(h+menu::root_offset+values.layout.meters[0].fill_offset)==125);
    assert(ld32(h+menu::root_offset+values.layout.meters[1].fill_offset)==187);
    assert(std::equal(entry_before.begin(),entry_before.end(),g_ram+entry));
    assert(std::equal(template_before.begin(),template_before.end(),g_ram+values.widgets));

    // Run the real page update and pointer mailbox against a controlled
    // acknowledged child surface. Holding an original navigation direction
    // has repeat state even on frames with no newly pressed button. It must
    // retain priority over a click on Apply, just as in the original parent.
    binding.update_continuation=0x7000;binding.update_caller=0x8000;
    binding.input=0x2000;binding.fade=0x2100;
    auto &bridge=desktop_input::pointer_bridge();
    for(unsigned input=0;input<7;++input) {
        menu::host_reset();menu::pointer_reset();bridge.clear();
        host={};host.available=true;host.advanced=host.audio=true;menu::host_publish(host);
        put32(h+12,2);put64(h+16,menu::view().epoch);put64(h+24,0);
        put32(owner,h+menu::child_offset);st16(owner+binding.selected_offset,3);menu::decorate_child_chrome(h,binding,host,3,false);
        put64(owner-16,binding.update_caller);st8(binding.fade,128);
        std::memset(g_ram+binding.input,0,40);
        bridge.publish_environment({true,true,false,1});
        menu::PointerSnapshot candidate{};
        candidate.generation=1;candidate.frame=10;candidate.viewport=1;
        candidate.epoch=menu::view().epoch;candidate.owner=owner;candidate.header=h;
        candidate.audio=host.audio;candidate.advanced=host.advanced;candidate.layout=at1::pc_settings::layout(host);candidate.selected=3;candidate.completed=menu::view().completed;
        candidate.bounds[input==6?6:5]={0,0,640*menu::pointer_units,448*menu::pointer_units}; // Apply hit, independent of selected FPS
        for(unsigned i=0;i<7;++i)
            std::copy_n(g_ram+h+menu::strings_offset+(i+1)*menu::string_bytes,61,candidate.text[i].begin());
        menu::pointer_draw=candidate;menu::pointer_binding=binding;menu::pointer_pending_draw=true;
        menu::PointerSnapshot presented{};
        assert(menu::pointer_collect(10,1,presented) && menu::pointer_present(presented,100));
        bridge.publish({desktop_input::SurfaceKind::menu,100,10,false,true,true});
        assert(bridge.click(10,32768,32768,false).owned);
        c={};c.r[16].d[0]=owner;c.r[29].d[0]=owner-32;
        c.r[28].d[0]=binding.global_pointer;c.r[31].d[0]=binding.update_continuation;
        if(input==1)st32(binding.input+8,32); // original adjustment
        if(input==2)c.r[2].d[0]=1;           // original confirm on FPS
        if(input==3)c.r[2].d[0]=2;           // original cancel
        if(input==4)st16(binding.input+26,1);// original vertical repeat
        if(input==5)st16(binding.input+30,1);// original horizontal repeat
        assert(menu::update_page(c,binding));
        menu::HostRequest request{};
        if(input<4 || input==6) {
            assert(menu::host_take(request));
            assert(request.command==(input==6?menu::Command::basic:input==0?menu::Command::apply:input==3?menu::Command::basic:menu::Command::fps));
        } else {
            assert(!menu::host_take(request));
            assert(ld16(owner+binding.selected_offset)==3);
            std::memset(g_ram+binding.input,0,40);
            assert(menu::update_page(c,binding));
            assert(!menu::host_take(request)); // discarded click cannot replay after key release
        }
    }
    std::cout<<"PASS actual PC settings decorator: source admission, rows, note, root entry, untouched CPU/ownership\n";
}
