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
    binding.wrapper_caller=0x1234;binding.prepare_continuation=0x5678;binding.global_pointer=0xa7ea70;binding.selected_offset=20;
    constexpr unsigned arts[]{0x1000,0x1100};
    for(unsigned i=0;i<2;++i)ps2::store(binding.pc_chrome.data()+48*i,arts[i]);
    auto put32=[](unsigned p,unsigned v){std::memcpy(g_ram+p,&v,4);};
    auto put64=[](unsigned p,std::uint64_t v){std::memcpy(g_ram+p,&v,8);};
    put32(h,menu::magic);put32(h+4,owner);put32(h+8,h+menu::extra_bytes);put32(h+12,2);
    put32(owner,h+menu::child_offset);
    menu::create_child(h);
    put64(h+40,binding.wrapper_caller);put64(owner+binding.wrapper_return_offset,binding.wrapper_caller);
    Cpu c{};c.r[17].d[0]=owner;c.r[29].d[0]=owner-32;c.r[31].d[0]=binding.prepare_continuation;c.r[28].d[0]=binding.global_pointer;
    menu::HostView host;host.available=true;host.width=1280;host.height=720;host.fullscreen=true;host.fps=120;
    auto line=[](unsigned index){
        std::string result;
        const auto address=menu::string_address(h,index);
        assert(menu::read_pc_source(address,result));
        return result;
    };
    const auto before_child=std::vector(g_ram+h,g_ram+h+menu::extra_bytes);
    menu::host_publish(host);
    const auto cpu=c;
    menu::decorate_page(c,binding);
    assert(!std::memcmp(&c,&cpu,sizeof c));
    assert(std::equal(before_child.begin(),before_child.end(),g_ram+h));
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
        host={};host.available=true;host.audio=host.audio_levels=input==6;menu::host_publish(host);
        put32(h+12,2);put64(h+16,menu::view().epoch);put64(h+24,0);
        put32(owner,h+menu::child_offset);st16(owner+binding.selected_offset,2);
        put64(owner-16,binding.update_caller);st8(binding.fade,128);
        std::memset(g_ram+binding.input,0,40);
        bridge.publish_environment({true,true,false,1});
        menu::PointerSnapshot candidate{};
        candidate.generation=1;candidate.frame=10;candidate.viewport=1;
        candidate.epoch=menu::view().epoch;candidate.owner=owner;candidate.header=h;
        candidate.audio=host.audio;candidate.audio_levels=host.audio_levels;
        candidate.bounds[input==6?6:5]={0,0,640*menu::pointer_units,448*menu::pointer_units}; // Apply hit, independent of selected FPS
        candidate.selected=2;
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
            assert(request.command==(input==6?menu::Command::audio:input==0?menu::Command::apply:input==3?menu::Command::cancel:menu::Command::fps));
        } else {
            assert(!menu::host_take(request));
            assert(ld16(owner+binding.selected_offset)==2);
            std::memset(g_ram+binding.input,0,40);
            assert(menu::update_page(c,binding));
            assert(!menu::host_take(request)); // discarded click cannot replay after key release
        }
    }
    std::cout<<"PASS actual PC settings decorator: source admission, panel ownership, root entry and acknowledged pointer input\n";
}
