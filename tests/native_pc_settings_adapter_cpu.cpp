#include "../native/at1_system_menu.cpp"
#include "fixtures/system_value_font_boundary.hpp"
#include <cassert>
#include <iostream>
#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {

std::uint64_t frame_count(){return 10;}
std::uint64_t frames_run(){return 10;}
bool preempt(Cpu &) { std::abort(); }
}
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
int main() {
    using namespace ps2;namespace menu=ps2::at1_system_menu;
    constexpr unsigned owner=0x1800000,bytes=1600,h=owner+bytes;
    menu::PageBinding binding{};binding.owner_bytes=bytes;binding.wrapper_return_offset=1584;
    binding.wrapper_caller=0x1234;binding.prepare_continuation=0x5678;binding.global_pointer=0xa7ea70;binding.selected_offset=20;binding.rows_offset=22;
    binding.pc_origin_x=179;
    for(unsigned i=0;i<binding.pc_skin.size();++i)
        binding.pc_skin[i]={1,111,0,222,19,4,4,0,0,0};
    binding.pc_skin[at1::pc_settings::arrow_art].width=16;
    binding.pc_skin[at1::pc_settings::arrow_art].height=20;
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    auto put32=[](unsigned p,unsigned v){std::memcpy(g_ram+p,&v,4);};
    auto put64=[](unsigned p,std::uint64_t v){std::memcpy(g_ram+p,&v,8);};
    put32(h,menu::magic);put32(h+4,owner);put32(h+8,h+menu::extra_bytes);put32(h+12,2);
    put32(owner,h+menu::child_offset);
    menu::native_slot(h+menu::child_offset);
    put64(h+40,binding.wrapper_caller);put64(owner+binding.wrapper_return_offset,binding.wrapper_caller);
    Cpu c{};c.r[17].d[0]=owner;c.r[29].d[0]=owner-32;c.r[31].d[0]=binding.prepare_continuation;c.r[28].d[0]=binding.global_pointer;
    menu::HostView host;host.available=true;host.width=1280;host.height=720;host.fullscreen=true;host.fps=120;
    auto line=[](unsigned index){
        std::u32string text;
        assert(at1::pc_settings::caption(index,menu::prepared_page->model,text,at1::pc_settings::Locale::source));
        text.resize(std::min<std::size_t>(30,text.size()));return std::string(text.begin(),text.end());
    };
    std::vector<menu::HostView> views{host};
    host.fps=0;host.desktop_width=2560;host.desktop_height=1440;views.push_back(host);
    auto windowed=host;windowed.fullscreen=false;views.push_back(windowed);
    auto more=host;more.section=ps2::at1_system_menu::Section::game;more.cursor=0;views.push_back(more);
    more.cursor=200;more.fps=117;views.push_back(more);
    auto walls=more;walls.section = ps2::at1_system_menu::Section::packs;walls.packs_available=walls.walls_available=true;views.push_back(walls);
    walls.next_installed_walls=walls.walls_pending=true;views.push_back(walls);
    auto audio=host;audio.section=ps2::at1_system_menu::Section::audio;audio.audio_background=1;views.push_back(audio);
    audio.soundtrack_available=true;views.push_back(audio);
    audio.next_installed_soundtrack=audio.soundtrack_pending=true;views.push_back(audio);
    auto display=host;display.section=ps2::at1_system_menu::Section::display;display.next_widescreen=true;
    display.aspect_pending=true;display.render_percent=150;views.push_back(display);
    display.save_for_restart=true;views.push_back(display);
    g_ram[owner+20]=4;menu::host_publish(display);menu::decorate_page(c,binding);
    assert(line(5)=="> Save for restart" && line(8)=="Applies on next launch");
    display.save_for_restart=false;display.unchanged=true;views.push_back(display);
    menu::host_publish(display);menu::decorate_page(c,binding);
    assert(line(5)=="> Back to basic" && line(6).empty()); // The * stays as next-boot information, not a dirty bit.
    auto preview=host;preview.preview=true;views.push_back(preview);
    preview.recovery=true;views.push_back(preview);
    preview.note={at1::settings::StatusCode::diagnostic,"REVERT FAILED: source fixture refused"};views.push_back(preview);
    for(const auto &candidate:views)for(unsigned selected=0;selected<at1::pc_settings::layout(candidate).count;++selected) {
        g_ram[owner+20]=selected;menu::host_publish(candidate);
        const Cpu cpu=c;const auto before=std::vector<std::uint8_t>(g_ram+owner,g_ram+h+menu::extra_bytes);
        menu::decorate_page(c,binding);assert(!std::memcmp(&c,&cpu,sizeof c));
        const auto expected=at1::pc_settings::build(candidate,selected);
        for(unsigned i=0;i<7;++i)assert(menu::prepared_page->model.rows[i]==expected.rows[i]);
        assert(menu::prepared_page->model.note==expected.note);
        const auto layout=at1::pc_settings::layout(candidate);
        assert(ld16(owner+binding.rows_offset)==layout.count);
        const auto cmd=layout.actions[selected];using C=menu::Command;
        const bool adjust=!candidate.preview&&!candidate.recovery&&
            (cmd==C::fullscreen||cmd==C::render_percent||cmd==C::fps||
             (cmd==C::resolution&&!candidate.fullscreen)||cmd==C::aspect||cmd==C::cursor||cmd==C::language||
              cmd==C::audio_output||cmd==C::background_audio||cmd==C::soundtrack||cmd==C::wall_textures);
        const auto scene=menu::page_scene(c,binding,*menu::prepared_page,0,0).sprites;
        assert(std::count_if(scene.begin(),scene.end(),[](const auto &s){
            return s.source.width==16 && s.source.height==20;
        })==(adjust?2:0));
        // The private source and the native Cyrillic compositor must agree.
        for(unsigned i=1;i<=8;++i) {
            if(i!=8 && i>layout.count)continue;
            std::u32string ru;assert(at1::pc_settings::russian_line(i,menu::prepared_page->model,ru));
            assert(ru.size()<=menu::line_glyphs);
        }
        for(unsigned i=0;i<before.size();++i) {
            const auto p=owner+i;
            if(p!=owner+binding.rows_offset && p!=owner+binding.rows_offset+1)
                assert(g_ram[p]==before[i]);
        }
    }
    // A fully opaque caption is not enough to admit fixed-size hit boxes:
    // the row and its mirrored arrow still use the original scene scale.
    // Check publication against the same ordered chrome recipe at both
    // aspects for every PC page, selection and locale.
    const auto assert_page_hits=[&](bool root) {
        constexpr int gx=1728*16, gy=1824*16;
        const auto &page=*menu::prepared_page;
        const auto &model=page.model;
        const auto count=root ? 1u+model.exit_available : model.controls.count;
        for(const auto &[sx,sy]:std::array{std::pair{.75f,1.f},std::pair{1.f,.75f},
                                          std::pair{.75f,.75f},std::pair{1.f,1.f}}) {
            st32(0x56e288,std::bit_cast<std::uint32_t>(sx));
            st32(0x56e28c,std::bit_cast<std::uint32_t>(sy));
            menu::PointerSnapshot pointer;
            const auto scene=menu::page_scene(c,binding,page,gx,gy,&pointer);
            const bool settled=sx==1.f && sy==1.f;
            for(unsigned i=0;i<count;++i) {
                const auto p=root?(i?menu::exit_plate:menu::pc_entry_plate(model.exit_available)):menu::child_plate(i);
                const auto expected=settled?menu::plate_box(p,0,0,model.view.widescreen,at1::camera::active_x_scale()):std::array<int,4>{};
                assert(pointer.bounds[i]==expected);
                // The authored nine-slice pieces occupy the full bounds at
                // scale 1, but a smaller box in at least one axis otherwise.
                bool full_corner=false,full_end=false;
                for(const auto &sprite:scene.sprites) {
                    const auto &r=sprite.fixed16;
                    if(sprite.mode!=at1::pc_settings::SpriteMode::ordinary || sprite.additive)continue;
                    full_corner|=r.x==gx+16*p.x && r.y==gy+16*p.y && r.width==64 && r.height==64;
                    full_end|=r.x+r.width==gx+16*(p.x+p.width) && r.y+r.height==gy+16*(p.y+p.height) && r.width==64 && r.height==64;
                }
                assert((full_corner && full_end)==settled);
            }
            const auto adjust=!root && menu::child_adjustable(model.view,model.controls,model.selected,model.waiting);
            if(adjust && settled) {
                assert(pointer.arrow_row==model.selected);
                const auto p=menu::child_plate(model.selected);
                for(unsigned i=0;i<2;++i)assert(pointer.arrows[i]==menu::plate_box(menu::child_arrow(p,i),0,0,model.view.widescreen,at1::camera::active_x_scale()));
            } else {
                assert(pointer.arrow_row==at1::pc_settings::row_count);
                assert((pointer.arrows==std::array<std::array<int,4>,2>{}));
            }
        }
    };
    for(auto candidate:views)for(bool wide:{false,true})for(bool japanese:{false,true}) {
        candidate.widescreen=wide;candidate.japanese=japanese;
        for(unsigned row=0;row<at1::pc_settings::layout(candidate).count;++row) {
            g_ram[owner+20]=row;menu::host_publish(candidate);menu::decorate_page(c,binding);
            assert_page_hits(false);
        }
    }
    host.section=ps2::at1_system_menu::Section::display;g_ram[owner+20]=3;menu::host_publish(host);menu::decorate_page(c,binding);
    assert(line(4)=="> Present cap: Unlimited");
    std::u32string translated;assert(at1::pc_settings::russian_line(4,menu::prepared_page->model,translated) && translated==U"> Лимит FPS: выкл.");
    put64(h+24,4);menu::decorate_page(c,binding);assert(line(8)=="Waiting for host...");
    assert(!menu::child_adjustable(host,menu::prepared_page->model.controls,3,true));
    put64(h+24,0);host.note={at1::settings::StatusCode::diagnostic,"REVERT FAILED: error"};
    menu::host_publish(host);menu::decorate_page(c,binding);assert(line(8)=="REVERT FAILED: error");
    g_ram[owner+20]=2;host.widescreen=true;menu::host_publish(host);menu::decorate_page(c,binding);
    for(unsigned i=0;i<7;++i) {
        const auto r=menu::child_plate(i);
        assert(r.x==98+44*i/6 && r.width==262 && r.height==30);
    }
    const auto help=menu::help_plate(binding);assert(help.x==142 && help.y==302 && help.width==262);
    const auto title=menu::text_style(0,binding),row=menu::text_style(1,binding);
    assert(title.x==108 && title.y==4 && title.size==14);
    assert(row.x==108 && row.y==33 && row.size==14);
    const auto selected=menu::child_plate(2);
    assert(menu::child_arrow(selected,false).x==92 && menu::child_arrow(selected,true).x==378);
    host.widescreen=false;menu::host_publish(host);menu::decorate_page(c,binding);
    assert(menu::child_plate(0).x==98 && menu::child_plate(0).width==262);
    binding.widget_bytes=47*48;
    g_ram[owner+20]=6;put32(h+12,1);put32(owner,h+menu::root_offset);menu::decorate_page(c,binding);
    auto entry_scene=menu::page_scene(c,binding,*menu::prepared_page,0,0).sprites;
    // The campaign wrapper also owns the desktop exit on the same row.
    // A selected action has the same plate, additive selection and bezel
    // order as its neighbours, not just an unframed highlight.
    assert(entry_scene.size()==33 && !entry_scene[0].additive && entry_scene[9].additive);
    assert(!entry_scene[18].additive && !entry_scene[21].additive);
    for(bool wide:{false,true})for(bool japanese:{false,true}) {
        auto candidate=host;candidate.widescreen=wide;candidate.japanese=japanese;
        menu::host_publish(candidate);menu::decorate_page(c,binding);assert_page_hits(true);
    }
    menu::host_publish(host);menu::decorate_page(c,binding);

    assert(line(9)=="  PC settings" && line(10)=="  Quit to desktop");
    g_ram[owner+20]=5;menu::decorate_page(c,binding);
    entry_scene=menu::page_scene(c,binding,*menu::prepared_page,0,0).sprites;
    assert(entry_scene.size()==24 && !entry_scene.front().additive && line(9)=="  PC settings");
    assert(!entry_scene[12].additive && line(10)=="  Quit to desktop");
    g_ram[owner+20]=6;menu::decorate_page(c,binding);
    const auto before=std::vector<std::uint8_t>(g_ram+h,g_ram+h+menu::extra_bytes);
    c.r[31].d[0]^=4;menu::decorate_page(c,binding);assert(std::equal(before.begin(),before.end(),g_ram+h));

    // Selecting the appended PC entry keeps the original preparation charge,
    // but the immutable native page owns all six root rows. Neither the
    // retained template nor the small page marker may become a widget copy.
    menu::Binding values{};
    values.continuation=binding.prepare_continuation;values.global_pointer=binding.global_pointer;
    values.owner_bytes=bytes;values.caller_stack_bytes=32;values.selected_offset=binding.selected_offset;
    values.widgets=0x4000;values.widget_bytes=47*48;values.settings=0x5000;
    values.selection_table=0x5100;values.arrow_table=0x5200;values.instruction_budget=205;
    values.layout.choices={18*48,19*48,20*48};
    values.layout.meters={{{4,21*48,7,21*48+4,21*48+8,21*48+10,21*48+12},
                          {3,22*48,9,22*48+4,22*48+8,22*48+10,22*48+12}}};
    values.layout.modes={23*48,24*48};values.layout.stride=48;
    values.layout.visibility_offset=8;values.layout.extent=250;values.layout.divisor=100;
    values.layout.knob_bias=-5;
    for(unsigned i=0;i<6;++i){st32(values.selection_table+4*i,i);st32(values.arrow_table+4*i,6+2*i);}
    for(unsigned i=0;i<3;++i){
        values.choice_tables[i]=0x5300+8*i;
        for(unsigned n=0;n<2;++n)st32(values.choice_tables[i]+4*n,0x6000+8*i+4*n);
        st8(values.settings+i,i&1);
    }
    st8(values.settings+3,75);st8(values.settings+4,50);st8(values.settings+5,2);
    put32(owner,h+menu::root_offset);
    const auto page_before=std::vector(g_ram+h,g_ram+h+menu::extra_bytes);
    const auto template_before=std::vector(g_ram+values.widgets,g_ram+values.widgets+values.widget_bytes);
    Cpu prep{};prep.r[4].d[0]=owner;prep.r[29].d[0]=owner-32;
    prep.r[31].d[0]=values.continuation;prep.r[28].d[0]=values.global_pointer;
    prep.budget=values.instruction_budget-1;
    assert(menu::prepare_page(prep,values,binding));
    assert(prep.pc==values.continuation && prep.budget==0);
    assert(std::equal(page_before.begin(),page_before.end(),g_ram+h));
    assert(std::equal(template_before.begin(),template_before.end(),g_ram+values.widgets));
    // A lost ownership proof cannot fall through to the original 47-record
    // writer: the native extension now contains only the marker and mailbox.
    for(unsigned fault=0;fault<10;++fault) {
        auto rejected=prep;
        rejected.budget=1000;
        const unsigned at=fault<3?h+4*fault:fault==3?h+12:fault==4?owner:owner+binding.wrapper_return_offset;
        const auto saved=ld64(at);
        if(fault<6)st32(at,ld32(at)^4u);
        if(fault==6)rejected.r[4].d[0]|=1ull<<32;
        if(fault==7)rejected.r[29].d[0]+=16;
        if(fault==8)rejected.r[31].d[0]+=4;
        if(fault==9)rejected.r[28].d[0]+=4;
        const auto before=rejected;
        const auto memory=std::vector(g_ram,g_ram+kRamSize);
        bool refused=false;
        try {if(!menu::prepare_page(rejected,values,binding))menu::prepare(rejected,values);}
        catch(const std::runtime_error &e) {refused=std::string_view(e.what())=="owned native System preparation refused";}
        assert(refused && !std::memcmp(&before,&rejected,sizeof before));
        assert(std::equal(memory.begin(),memory.end(),g_ram));
        st64(at,saved);
    }
    // Before native initialization, the original template is still a valid
    // owner. Refusal keeps its previous table preparation behavior.
    const auto original_widgets=binding.widgets;binding.widgets=values.widgets;
    st32(h+12,0);st32(owner,values.widgets);
    auto original_page=prep;original_page.budget=1000;
    const auto original_cpu=original_page;
    assert(!menu::prepare_page(original_page,values,binding));
    assert(!std::memcmp(&original_page,&original_cpu,sizeof original_cpu));
    const auto reserved=std::vector(g_ram+h,g_ram+h+menu::extra_bytes);
    menu::prepare(original_page,values);
    for(unsigned i=0;i<18;++i)assert(ld16(values.widgets+i*48+8)==0xffff);
    for(unsigned i=0;i<3;++i)assert(ld32(values.widgets+values.layout.choices[i])==0x6000+8*i+4*(i&1));
    assert(ld32(values.widgets+values.layout.meters[0].fill_offset)==125);
    assert(ld32(values.widgets+values.layout.meters[1].fill_offset)==187);
    assert(std::equal(reserved.begin(),reserved.end(),g_ram+h));
    std::copy(template_before.begin(),template_before.end(),g_ram+values.widgets);
    binding.widgets=original_widgets;st32(h+12,1);st32(owner,h+menu::root_offset);

    // Run the real page update and pointer mailbox against a controlled
    // acknowledged child surface. Holding an original navigation direction
    // has repeat state even on frames with no newly pressed button. It must
    // retain priority over a click on Apply, just as in the original parent.
    binding.update_continuation=0x7000;binding.update_caller=0x8000;
    binding.input=0x2000;binding.fade=0x2100;
    auto &bridge=desktop_input::pointer_bridge();
    enum { click_apply, right, confirm, back, repeat_y, repeat_x, click_back,
           stale_click, stale_confirm, stale_finish, keep, retry, finish, retry_back, cases };
    for(unsigned input=0;input<cases;++input) {
        menu::host_reset();menu::pointer_reset();bridge.clear();
        host={};host.available=true;host.section=ps2::at1_system_menu::Section::display;
        host.preview=input>=stale_click;
        host.recovery=input==retry || input==retry_back;
        menu::host_publish(host);
        put32(h+12,2);put64(h+16,menu::view().epoch);put64(h+24,0);
        put32(owner,h+menu::child_offset);st16(owner+binding.selected_offset,3);
        put64(owner-16,binding.update_caller);st8(binding.fade,128);
        std::memset(g_ram+binding.input,0,40);
        bridge.publish_environment({true,true,false,1});
        menu::PointerSnapshot candidate{};
        candidate.generation=1;candidate.frame=10;candidate.viewport=1;
        candidate.epoch=menu::view().epoch;candidate.owner=owner;candidate.header=h;
        candidate.bounds[input==click_back?5:4]={0,0,640*menu::pointer_units,448*menu::pointer_units}; // Apply hit, independent of selected FPS
        Cpu decoration{};decoration.r[17].d[0]=owner;decoration.r[29].d[0]=owner-32;
        decoration.r[31].d[0]=binding.prepare_continuation;decoration.r[28].d[0]=binding.global_pointer;
        menu::decorate_page(decoration,binding);
        candidate.page=menu::prepared_page;
        menu::pointer_draw=candidate;menu::pointer_binding=binding;menu::pointer_pending_draw=true;
        const auto *presented=menu::pointer_collect(10,1,true);
        assert(presented && menu::pointer_present(*presented,100));
        bridge.publish({desktop_input::SurfaceKind::menu,100,10,false,true,true});
        if(input==finish || input==stale_finish)
            assert(desktop_input::keyboard_navigation().request_settings_finish(bridge.environment()));
        else assert(bridge.click(10,32768,32768,false).owned);
        c={};c.r[16].d[0]=owner;c.r[29].d[0]=owner-32;
        c.r[28].d[0]=binding.global_pointer;c.r[31].d[0]=binding.update_continuation;
        if(input==right)st32(binding.input+8,32); // original adjustment
        if(input==confirm)c.r[2].d[0]=1;           // original confirm on FPS
        if(input==back)c.r[2].d[0]=2;           // original cancel
        if(input==repeat_y)st16(binding.input+26,1);// original vertical repeat
        if(input==repeat_x)st16(binding.input+30,1);// original horizontal repeat
        if(input==stale_confirm) {
            st16(owner+binding.selected_offset,4); // Keep becomes Back after rollback.
            c.r[2].d[0]=1;
            host.preview=false;host.unchanged=true;
            menu::host_publish(host);
        }
        if(input==retry_back)c.r[2].d[0]=2;
        if(input==stale_click || input==stale_finish) {
            // A timeout rollback can fail between presentation and delivery.
            // Keep and Retry occupy the same row and use the same command.
            host.recovery=true;
            menu::host_publish(host);
        }
        assert(menu::update_page(c,binding));
        menu::HostRequest request{};
        if(input>=keep) {
            assert(menu::host_take(request) && request.preview && request.recovery==host.recovery);
            const auto expected=input==finish ? menu::Command::finish :
                                input==retry_back ? menu::Command::cancel : menu::Command::apply;
            assert(request.command==expected);
            auto wrong=request;wrong.recovery=!request.recovery;
            assert(!menu::host_complete(wrong,host,true));
            assert(menu::host_complete(request,host,false));
            assert(menu::update_page(c,binding) && !ld64(h+24) && ld32(h+12)==2);
        } else if(input<=back || input==click_back) {
            assert(menu::host_take(request));
            const auto expected=input==click_back || input==back ? menu::Command::basic :
                                input==click_apply ? menu::Command::apply : menu::Command::fps;
            assert(request.command==expected && !request.preview && !request.recovery);
        } else {
            assert(!menu::host_take(request));
            assert(ld16(owner+binding.selected_offset)==(input==stale_confirm?4:3));
            if(input==stale_finish) {
                host.recovery=false;menu::host_publish(host); // no replay on another preview
            }
            std::memset(g_ram+binding.input,0,40);
            assert(menu::update_page(c,binding));
            assert(!menu::host_take(request)); // a discarded click cannot replay
        }
    }
    std::cout<<"PASS actual PC settings decorator: source admission, rows, note, root entry, untouched CPU/ownership\n";
}
