// Actual System producer -> Coordinator -> source scene ACK -> PointerBridge
// -> page command. Only guest RAM, raster, and presentation are fixtures.
#include "native_pc_window_fixture.hpp"
#include "../../native/at1_desktop_pointer.cpp"
#include "ps2/native_video.hpp"
#include <thread>
#ifdef AT1_PC_WINDOW_SDL
#include "desktop_input.hpp"
#endif

namespace {
struct CoordinatedPage {
    Fixture f;
    desktop_input::PointerBridge &bridge=desktop_input::pointer_bridge();
    ps2::at1_pointer::Runtime choice{bridge};
    ps2::at1_dialogue_pointer::Bridge dialogue;
    // Production owns the large coordinator statically; keep independent test
    // sessions off the main stack as well, including under ASan redzones.
    std::unique_ptr<ps2::at1_desktop_pointer::Coordinator> coordinator_owner=
        std::make_unique<ps2::at1_desktop_pointer::Coordinator>(bridge,choice,dialogue);
    ps2::at1_desktop_pointer::Coordinator &coordinator=*coordinator_owner;
    std::vector<desktop_input::PointerDispatch> dispatched;
    explicit CoordinatedPage(coords::DisplayMetrics display={1920,1080,1920,1080,1},bool wide=false)
        :f(display,wide) {
        assert(coordinator.bind_cold_boot(ps2::at1_dialogue_pointer::retail_sha256));
        coordinator.frame_boundary(ram());
        bridge.set_event_sink([this](const auto &event){dispatched.push_back(event);});
    }
    ~CoordinatedPage(){bridge.set_event_sink({});coordinator.cancel();}
    static std::span<const std::uint8_t> ram(){return {ps2::g_ram,ps2::kRamSize};}
    page::PointerSnapshot submit(bool source_viewport_matches=true) {
        drain();f.draw();const auto p=page::pointer_draw;
        ++ps2::pc_frame;
        coordinator.on_frame_submitted(ram(),ps2::pc_frame,source_viewport_matches);
        assert(p.frame==ps2::pc_frame);
        return p;
    }
    bool ack(const page::PointerSnapshot &p,bool success=true,bool renderer_viewport_matches=true) {
        bool accepted=false;
        std::thread render([&]{accepted=coordinator.on_frame_presented(p.frame,success,renderer_viewport_matches);});
        render.join();return accepted;
    }
    void drain(){coordinator.frame_boundary(ram());}
    bool keys(){return desktop_input::keyboard_navigation().active(ps2::pc_frame,bridge.environment());}
    void no_dispatch() {
        const auto before=dispatched.size();
        assert(!bridge.click(ps2::pc_frame,32768,32768,false).generation);
        assert(dispatched.size()==before);
    }
    void blocked() {assert(!page::pointer_surface&&!keys());no_dispatch();}
    using Space=desktop_input::PointerSpace;
    desktop_input::PointerDispatch click_row(const page::PointerSnapshot &p,unsigned row,Space space=Space::source_scene) {
        const auto d=bridge.environment();
        const auto fitted=ps2::native_video::fit(d.client_width,d.client_height,p.wide);
        const desktop_input::ClientViewport viewport{fitted.x,fitted.y,fitted.width,fitted.height};
        const bool classic=space==Space::source_classic;
        const auto classic_fit=ps2::native_video::fit(d.drawable_width,d.drawable_height,false);
        const desktop_input::ClientViewport classic_drawable{classic_fit.x,classic_fit.y,classic_fit.width,classic_fit.height};
        if(classic && d.drawable_width==2560 && d.drawable_height==1440)
            assert((std::array{classic_fit.x,classic_fit.y,classic_fit.width,classic_fit.height}==std::array{320,0,1920,1440}));
        const auto picture=classic?classic_fit:fitted;
        const auto client_x=[&](int pixel){return classic?int(std::int64_t(pixel)*d.client_width/d.drawable_width):pixel;};
        const auto client_y=[&](int pixel){return classic?int(std::int64_t(pixel)*d.client_height/d.drawable_height):pixel;};
        auto painted_bounds=p.bounds[row];
        if(classic) {
            const auto widget=f.widget(row);
            const int left=179+page::read<std::uint16_t>(widget+4);
            const int right=left+page::read<std::uint32_t>(widget+16);
            painted_bounds[0]=left*page::pointer_units;
            painted_bounds[2]=right*page::pointer_units;
            assert(page::pointer_shown.bounds[row]==painted_bounds);
        }
        const auto [nx,ny]=Fixture::center(painted_bounds);
        const int x=client_x(picture.x+nx*picture.width/65536),y=client_y(picture.y+ny*picture.height/65536);
        const auto click=[&](int px,int py,std::uint64_t revision) {
            return bridge.click_window(ps2::pc_frame,px,py,viewport,revision,false,classic_drawable);
        };
        const auto n=dispatched.size();
        // Neither the bars around the source scene nor the wrong revision can
        // dispatch to the currently visible owner.
        if(picture.x>0)assert(!click(client_x(picture.x-1),y,d.viewport_revision).generation);
        if(picture.y>0)assert(!click(x,client_y(picture.y-1),d.viewport_revision).generation);
        assert(!click(x,y,d.viewport_revision+1).generation);
        assert(dispatched.size()==n);
        const auto result=click(x,y,d.viewport_revision);
        assert(result.owned&&result.generation&&!result.buttons&&dispatched.size()==n+1);
        const auto event=dispatched.back();
        const int px=classic?int(std::int64_t(x)*d.drawable_width/d.client_width):x;
        const int py=classic?int(std::int64_t(y)*d.drawable_height/d.client_height):y;
        assert(event.space==space);
        assert(event.command.x==int(std::int64_t(px-picture.x)*65536/picture.width));
        assert(event.command.y==int(std::int64_t(py-picture.y)*65536/picture.height));
        assert(event.command.presented_frame==p.frame&&event.viewport_revision==d.viewport_revision);
        return event;
    }
    void activate(const page::PointerSnapshot &p,unsigned row,page::Command command,Space space=Space::source_scene) {
        assert(bridge.submit(click_row(p,row,space),ps2::pc_frame));
        f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==command&&request.step==1);
        assert(page::host_complete(request,f.host,true));f.update();
        assert(!page::host_take(request));
    }
};

// Feed the actual root-list and nine-slice meter observers with source-shaped
// guest records and a central GS sprite packet for each of the two meters.
void draw_root_meters(Fixture &f) {
    auto &b=f.binding;b.widget_bytes=47*48;
    b.root_meter_indices={22,31};b.root_meter_layout={100,10,7,82,100,10,7,82};
    const auto root=f.header+page::root_offset;
    page::write(f.header+12,1u);page::write(Fixture::owner,root);
    f.cpu.r[16].d[0]=root;assert(page::draw_native_list(f.cpu,b)==0);
    for(unsigned i=0;i<2;++i) {
        const auto widget=root+b.root_meter_indices[i]*48,sprite=0x34000+i*0x100;
        auto *const record=b.root_meter_widgets.data()+i*48;
        auto *const descriptors=b.root_meter_sprites.data()+i*180;
        ps2::store(record,sprite);ps2::store<std::uint16_t>(record+12,11);
        for(unsigned j=0;j<180;++j)descriptors[j]=std::uint8_t(j*29+7+i);
        page::copy(widget,record,48);page::copy(sprite,descriptors,180);
        f.cpu.r[16].d[0]=widget;assert(page::draw_native_list(f.cpu,b)==0);
        constexpr unsigned packet=0x22000;
        constexpr unsigned stack=Fixture::sp-2560;
        page::write<std::uint64_t>(stack+96,0x120d88);page::write<std::uint64_t>(stack+328,0x11715c);
        page::write(Fixture::context,packet+80);
        auto word=[&](unsigned offset,std::uint64_t value){page::write(packet+offset,value);};
        auto xyz=[](unsigned x,unsigned y){return std::uint64_t((1728+x)*16)|(std::uint64_t((1824+y)*16)<<16);};
        word(0,0x8400000000008001ull);word(8,0xf5353160ull);word(16,342);word(24,0x1001ull+i);
        word(32,128ull<<24);word(48,xyz(200,150+i*30));word(64,xyz(300,160+i*30));
        auto c=f.cpu;c.r[12].d[0]=packet;c.r[16].d[0]=Fixture::context;c.r[17].d[0]=sprite+80;c.r[29].d[0]=stack;
        page::observe_root_meter(c,b);
    }
    const auto label=root+b.widget_bytes;
    page::text_widget(label,f.header,9,b);page::write(label+48,0u);
    page::string(f.header,9,"  PC settings");f.cpu.r[16].d[0]=label;
}
}

int main() {
    // Check the source-space path at both aspects and actual client/drawable
    // DPI differences. Rows dispatch to real host commands, not the guest pad.
    const std::array<coords::DisplayMetrics,5> displays{{{1920,1080,1920,1080,1},
        {1440,1080,1440,1080,2},{2560,1440,2560,1440,3},{1280,720,2560,1440,4},
        {1280,720,1600,900,5}}};
    constexpr std::array commands{page::Command::resolution,page::Command::fullscreen,page::Command::fps,
                                  page::Command::display,page::Command::audio};
    for(unsigned i=0;i<displays.size();++i)for(bool wide:{false,true}) {
        CoordinatedPage h(displays[i],wide);
        const auto p=h.submit();assert(!p.root&&p.wide==wide);
        assert(h.coordinator.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
        h.blocked();assert(h.ack(p));h.blocked(); // render only queues an ACK
        h.drain();assert(page::pointer_surface&&h.keys());
        h.activate(p,i,commands[i]);
    }

    // QHD can present the proved wide source in the actual 1920x1440
    // pillarboxed GS viewport. The fallback paints unprojected source edges,
    // so use that hit map and actual fit, not the requested widescreen map.
    for(const auto d:{displays[2],displays[3]}) {
        CoordinatedPage h(d,true);
        at1::camera::publish_x_scale(.8f); // non-binary scale is not exactly reversible in fixed96
        const auto wide=h.submit();assert(h.ack(wide));h.drain();
        const auto old_click=h.click_row(wide,0);
        const auto p=h.submit();assert(p.bounds==wide.bounds);
        assert(p.bounds[0][0]!=222*page::pointer_units);
        assert(h.ack(p,true,false));
        at1::camera::publish_x_scale(.5f); // a newer source chart before fallback ACK is processed
        h.drain();assert(h.keys());
        constexpr auto units=page::pointer_units;
        assert((page::pointer_shown.bounds[0]==std::array{222*units,79*units,544*units,105*units}));
        for(unsigned i=0;i<2;++i) {
            const auto widget=h.f.widget(page::arrow_slot+i);
            const int x=179+page::read<std::uint16_t>(widget+4);
            const auto sprite=page::read<std::uint32_t>(widget);
            const int w=page::read<std::uint16_t>(sprite+10);
            assert(page::pointer_shown.arrows[i][0]==x*page::pointer_units);
            assert(page::pointer_shown.arrows[i][2]==(x+w)*page::pointer_units);
        }
        assert(!h.bridge.submit(old_click,ps2::pc_frame));
        h.activate(p,0,page::Command::resolution,CoordinatedPage::Space::source_classic);
        at1::camera::publish_x_scale(.75f);
    }
    // Unproved submissions and unexpected fallback from a classic layout do
    // not grant a pointer. A successful source ACK can still admit the keys.
    for(unsigned failure=0;failure<4;++failure) {
        CoordinatedPage h({1920,1080,1920,1080,1},failure!=2);
        const auto p=h.submit(failure>=2);
        assert(h.ack(p,failure!=3,failure==0));h.drain();h.no_dispatch();
        assert(h.keys()==(failure!=3));
        assert(!h.ack(p));h.drain();h.no_dispatch();
        assert(h.keys()==(failure!=3));
        const auto next=h.submit();assert(h.ack(next));h.drain();
        h.activate(next,1,page::Command::fullscreen);
    }
    {
        CoordinatedPage h;const auto first=h.submit(),second=h.submit();
        auto unknown=second;++unknown.frame;assert(!h.ack(unknown));h.blocked();
        assert(h.ack(second));assert(!h.ack(first));h.drain();
        assert(page::pointer_shown.frame==second.frame);
        h.activate(second,2,page::Command::fps);
    }
    {
        CoordinatedPage h;const auto p=h.submit();assert(h.ack(p));
        ps2::pc_frame+=3;h.drain();h.blocked();
    }

    // Host revision, focus and source owner changes revoke a queued ACK.
    for(unsigned change=0;change<4;++change) {
        CoordinatedPage h;const auto p=h.submit();assert(h.ack(p));
        if(change==0) {
            auto resized=h.f.display;++resized.revision;resized.drawable_width+=80;h.f.publish(resized);
        } else if(change==1) {
            auto environment=h.bridge.environment();environment.focused=false;h.bridge.publish_environment(environment);
        } else if(change==2)page::pointer_reset();
        else h.coordinator.cancel();
        h.drain();h.blocked();assert(!h.ack(p));
    }

    // Actual host resize changes the viewport revision. A queued click must
    // die both before bridge delivery and before consumption by the page.
    for(bool deferred:{false,true}) {
        CoordinatedPage h;const auto p=h.submit();assert(h.ack(p));h.drain();
        const auto event=h.click_row(p,0);
        if(!deferred)assert(h.bridge.submit(event,ps2::pc_frame));
        auto resized=h.f.display;++resized.revision;resized.drawable_width+=80;h.f.publish(resized);
        if(deferred)assert(!h.bridge.submit(event,ps2::pc_frame));
        h.f.update();page::HostRequest request;assert(!page::host_take(request));
        h.drain();h.blocked();
        const auto fresh=h.submit();assert(h.ack(fresh));h.drain();h.activate(fresh,0,page::Command::resolution);
    }

    // The root still publishes its stock meter positions from authenticated
    // guest draw packets, and the added PC entry remains source-aligned.
    for(bool wide:{false,true}) {
        CoordinatedPage h({1920,1080,1920,1080,1},wide);draw_root_meters(h.f);
        const auto p=h.submit();assert(p.root);assert(h.ack(p));h.drain();
        for(unsigned i=0;i<2;++i) {
            const auto &meter=p.original[18+i];assert(meter.shown&&meter.tex0==0x1001ull+i);
            const auto x=[&](int gs){return wide?(80*64+gs*48):gs*64;};
            assert(meter.bounds64==(std::array{x(207),int(150+i*30)*64,x(289),int(160+i*30)*64}));
        }
        const auto [x,y]=Fixture::center(p.original[19].bounds64,64);
        assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        const auto event=h.dispatched.back();
        assert(event.space==desktop_input::PointerSpace::source_scene);
        assert(event.command.action==desktop_input::PointerAction::position&&event.command.target==5);
        assert(h.bridge.submit(event,ps2::pc_frame));
        unsigned row=99;bool cancel=true;int step=0,level=-1;
        assert(page::pointer_take(row,cancel,&step,&level)&&row==5&&!cancel&&step==1&&level==50);
        draw_root_meters(h.f);const auto fresh=h.submit();assert(h.ack(fresh));h.drain();
        assert(h.bridge.submit(h.click_row(fresh,0),ps2::pc_frame));
        assert(page::pointer_take(row,cancel)&&row==0&&!cancel);
        if(wide) {
            draw_root_meters(h.f);const auto fallback=h.submit();assert(h.ack(fallback,true,false));h.drain();
            h.no_dispatch(); // the child-only classic projection must not reuse root targets
        }
    }
#ifdef AT1_PC_WINDOW_SDL
    // Actual SDL queue and production State: focus loss/gain or suppression
    // happens before Coordinator gets a chance to read the host again.
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME queued System ACK lifecycle",0,0,1280,720,0);assert(window);
    for(unsigned boundary=0;boundary<3;++boundary) {
        CoordinatedPage h;
        desktop_input::State state;state.bind(window);state.set_focus(true);state.publish_environment(false,true);
        const auto first=h.submit();assert(h.ack(first));h.drain();
        const auto old_click=h.click_row(first,0); // waits in the common action queue
        const auto pending=h.submit();assert(h.ack(pending)); // waits in render ACK mailbox
        const auto before=h.bridge.environment();
        if(boundary==0) {
            SDL_Event event{};while(SDL_PollEvent(&event)){}
            for(Uint8 kind:{SDL_WINDOWEVENT_FOCUS_LOST,SDL_WINDOWEVENT_FOCUS_GAINED}) {
                event={};event.type=SDL_WINDOWEVENT;event.window.windowID=SDL_GetWindowID(window);event.window.event=kind;
                assert(SDL_PushEvent(&event)==1);
            }
            unsigned observed=0;
            while(SDL_PollEvent(&event))if(event.type==SDL_WINDOWEVENT&&
                (event.window.event==SDL_WINDOWEVENT_FOCUS_LOST||event.window.event==SDL_WINDOWEVENT_FOCUS_GAINED)) {
                state.handle(event,true,false,ps2::pc_frame);++observed;
            }
            assert(observed==2);
        } else if(boundary==1)state.suppress();
        else state.publish_environment(false,false);
        state.publish_environment(false,true);
        const auto after=h.bridge.environment();
        assert(after.focused&&after.viewport_revision>before.viewport_revision);
        assert(!h.bridge.submit(old_click,ps2::pc_frame));
        h.drain();h.blocked();assert(!h.ack(pending));
        const auto fresh=h.submit();assert(h.ack(fresh));h.drain();
        h.activate(fresh,0,page::Command::resolution);
    }
    {
        CoordinatedPage h({1280,720,1280,720,1},true);
        desktop_input::State state;state.bind(window);state.set_focus(true);state.publish_environment(true,true);
        const auto p=h.submit();assert(h.ack(p,true,false));h.drain();
        SDL_Event e{};e.button.windowID=SDL_GetWindowID(window);e.button.button=SDL_BUTTON_LEFT;
        const auto [nx,ny]=Fixture::center(p.bounds[0]);
        e.type=SDL_MOUSEBUTTONDOWN;e.button.x=159;e.button.y=ny*720/65536;
        state.handle(e,true,true,ps2::pc_frame);assert(h.dispatched.empty());
        e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,true,ps2::pc_frame);
        e.type=SDL_MOUSEBUTTONDOWN;e.button.x=160+nx*960/65536;
        state.handle(e,true,true,ps2::pc_frame);assert(h.dispatched.size()==1);
        assert(h.dispatched.back().space==CoordinatedPage::Space::source_classic);
        assert(h.bridge.submit(h.dispatched.back(),ps2::pc_frame));
        h.f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==page::Command::resolution&&request.step==1);
    }
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"System PC SDL PASS: classic viewport clicks, focus/suppression and fresh recovery\n";
#endif
    std::cout<<"System PC Coordinator PASS: source scene, viewport/DPI, ACK lifetime, root entry and meter packets\n";
}
