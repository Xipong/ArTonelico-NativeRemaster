// Actual System producer -> Coordinator -> source scene ACK -> PointerBridge
// -> page command. Only guest RAM, raster, and presentation are fixtures.
#include "../fixtures/ram_probe.hpp"
#include "native_pc_window_fixture.hpp"
#include "at1_guest_source_ram.hpp"
#include "input/desktop/coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/native_video.hpp"
#include <thread>
#ifdef AT1_PC_WINDOW_SDL
#include "desktop_input.hpp"
#endif

namespace {
struct CoordinatedPage {
    Fixture f;
    desktop_input::PointerBridge &bridge=desktop_input::pointer_bridge();
    ps2::at1_dialogue_pointer::Bridge dialogue;
    // Production owns the large coordinator statically; keep independent test
    // sessions off the main stack as well, including under ASan redzones.
    std::unique_ptr<ps2::at1_desktop_pointer::Coordinator> coordinator_owner=
        std::make_unique<ps2::at1_desktop_pointer::Coordinator>(bridge,dialogue);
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
    desktop_input::PointerDispatch click_row(const page::PointerSnapshot &p,unsigned row) {
        const auto d=bridge.environment();
        const auto picture=ps2::native_video::fit(d.client_width,d.client_height,p.wide);
        const desktop_input::ClientViewport viewport{picture.x,picture.y,picture.width,picture.height};
        const auto [nx,ny]=Fixture::center(p.bounds[row]);
        const int x=picture.x+nx*picture.width/65536,y=picture.y+ny*picture.height/65536;
        const auto click=[&](int px,int py,std::uint64_t revision) {
            return bridge.click_window(ps2::pc_frame,px,py,viewport,revision,false);
        };
        const auto n=dispatched.size();
        // Neither the bars around the source scene nor the wrong revision can
        // dispatch to the currently visible owner.
        if(picture.x>0)assert(!click(picture.x-1,y,d.viewport_revision).generation);
        if(picture.y>0)assert(!click(x,picture.y-1,d.viewport_revision).generation);
        assert(!click(x,y,d.viewport_revision+1).generation);
        assert(dispatched.size()==n);
        const auto result=click(x,y,d.viewport_revision);
        assert(result.owned&&result.generation&&!result.buttons&&dispatched.size()==n+1);
        const auto event=dispatched.back();
        assert(event.command.x==int(std::int64_t(x-picture.x)*65536/picture.width));
        assert(event.command.y==int(std::int64_t(y-picture.y)*65536/picture.height));
        assert(event.command.presented_frame==p.frame);
        return event;
    }
    void activate(const page::PointerSnapshot &p,unsigned row,page::Command command) {
        assert(bridge.submit(click_row(p,row),ps2::pc_frame));
        f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==command&&request.step==1);
        assert(page::host_complete(request,f.host,true));f.update();
        assert(!page::host_take(request));
    }
};

// Synthetic immutable recipe exercises the same page-to-ACK meter geometry.
void draw_root_meters(Fixture &f) {
    using namespace at1::system_menu;
    static const std::array<at1::pc_settings::Sprite,9> sprites=[] {
        std::array<at1::pc_settings::Sprite,9> value{};
        for(auto &s:value){s.texture=108;s.width=s.height=4;}
        return value;
    }();
    static constexpr std::array<Element,2> elements{{
        {PaintKind::panel,{17,94,108,18},{28,98,82,10},0,0,9,-1,-1,-1,18},
        {PaintKind::panel,{17,124,108,18},{28,128,82,10},0,0,9,-1,-1,-1,19}}};
    auto &b=f.binding;b.root_skin={elements,sprites};page::write(0xa7a778,0x80808080u);
    const auto root=f.header+page::root_offset;
    page::write(f.header+12,1u);page::write(Fixture::owner,root);
    page::native_slot(root);f.cpu.r[16].d[0]=root;
}

}

int main() {
    {
        // Cold atlas at the real descriptor/index from the reported crash.
        // Control only the named loader completion; run the actual page
        // admission, visible recipe, stack continuation and submission.
        CoordinatedPage h;
        using namespace ps2;
        constexpr unsigned descriptor=0xadeae0+107*320;
        for(unsigned i=0;i<9;++i)h.f.binding.pc_skin[i].texture=107;
        const char path[]="res/TIM/config/AT_CONFIG_MOJI.tm2";
        std::memset(g_ram+descriptor,0,320);
        copy_to_ram(descriptor+40,path,sizeof path);
        page::chrome_cold_descriptor=+[](unsigned index)->unsigned {
            return index==107 && ld16(0xadeae0+107*320+82)!=1 ? 0xadeae0+107*320 : 0;
        };
        auto &c=h.f.cpu;const auto &b=h.f.binding;
        c.r[31].d[0]=b.native_list_caller;c.r[4].d[0]=0x1234;
        c.r[8].d[0]=0x5678;c.f[4]=0x3f800000;c.hi.d[0]=0x9abc;
        const auto before=c;
        assert(page::prepare_native_list_texture(c,b));
        assert(c.r[4].w[0]==descriptor && c.r[29].w[0]<before.r[29].w[0]);
        assert(calls==0 && !page::pointer_pending_draw);
        // A yield does not rely on a live C++ call frame. Reconstitute the
        // CPU as the scheduler would, with the original EE RAM stack intact.
        Cpu resumed=c; c={}; c=resumed;
        c.r[31].d[0]=page::chrome_load_resume;c.pc=page::chrome_load_resume;
        c.r[4].d[0]=0;c.r[8].d[0]=~0ull;c.hi.d[0]=0;c.f[4]=0;c.budget-=25;
        st16(descriptor+82,1);
        assert(!page::prepare_native_list_texture(c,b));
        assert(!std::memcmp(c.r,before.r,sizeof c.r) && !std::memcmp(c.f,before.f,sizeof c.f));
        assert(c.hi.d[0]==before.hi.d[0] && c.budget==before.budget-25);
        assert(calls==0);
        h.f.draw();
        assert(calls==1 && !page::prepare_native_list_texture(c,b)); // warm path
        // Retirement makes the same resource cold again. Failed ingress is
        // not an infinite retry, does not submit a partial page, and restores ABI.
        st16(descriptor+82,0);
        assert(page::prepare_native_list_texture(c,b));
        c.r[31].d[0]=page::chrome_load_resume;c.pc=page::chrome_load_resume;
        bool refused=false;
        try{(void)page::prepare_native_list_texture(c,b);}catch(const std::runtime_error &error){
            refused=std::string(error.what()).find("did not load")!=std::string::npos;
        }
        assert(refused && c.r[29].w[0]==before.r[29].w[0] && calls==1);
        c.r[16].d[0]=h.f.list+48; // foreign list must not request cold resources
        assert(!page::prepare_native_list_texture(c,b) && calls==1);
        page::chrome_cold_descriptor=nullptr;
    }
    {
        CoordinatedPage h;
        using namespace ps2;
        const auto ram=guest_source_ram();
        unsigned unrelated=0,overlapping=0;
        constexpr unsigned capture=0x1e00000,battle_owner=0x863dd0;
        h.f.draw();
        constexpr auto background_window=0x1345e8u;
        st32(background_window,0x27bdffb0u);
        publish_ram_probe(capture,4,[&](std::uint8_t *bytes) {
            ++unrelated;std::memset(bytes,0x68,4);
        });
        Cpu backdrop_call{};
        h.coordinator.menu_keyboard_observe(backdrop_call,background_window);
        assert(deferred_ram::pending.load() && unrelated==0);
        ++pc_frame;
        h.coordinator.on_frame_submitted(ram,pc_frame);
        h.coordinator.frame_boundary(ram);
        assert(deferred_ram::pending.load() && unrelated==0);
        const auto snapshot=page::pointer_draw;
        assert(snapshot.frame==pc_frame && h.ack(snapshot));
        h.coordinator.frame_boundary(ram);
        assert(h.keys() && deferred_ram::pending.load() && unrelated==0);
        // Only the overlapping source should be materialized.
        publish_ram_probe(battle_owner,4,[&](std::uint8_t *bytes) {
            ++overlapping;std::memset(bytes,0,4);
        });
        h.coordinator.frame_boundary(ram);
        assert(!unrelated && overlapping==1 && deferred_ram::pending.load());
        assert(ld32(capture)==0x68686868 && unrelated==1 && ld32(battle_owner)==0);
    }

    // Check the source-space path at both aspects and actual client/drawable
    // DPI differences. Rows dispatch to real host commands, not the guest pad.
    const std::array<coords::DisplayMetrics,5> displays{{{1920,1080,1920,1080,1},
        {1440,1080,1440,1080,2},{2560,1440,2560,1440,3},{1280,720,2560,1440,4},
        {1280,720,1600,900,5}}};
    constexpr std::array commands{page::Command::resolution,page::Command::fullscreen,page::Command::render_percent,
                                  page::Command::fps};
    for(unsigned i=0;i<displays.size();++i)for(bool wide:{false,true}) {
        CoordinatedPage h(displays[i],wide);
        const auto p=h.submit();assert(!p.root&&p.wide==wide);
        assert(h.coordinator.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
        h.blocked();assert(h.ack(p));h.blocked(); // render only queues an ACK
        h.drain();assert(page::pointer_surface&&h.keys());
        const auto row=i%commands.size();
        h.activate(p,row,commands[row]);
    }

    // A successful Present publishes the visible scene before the EE
    // receives its ACK. The same System entry must stay clickable between
    // those operations, including across deferred dispatch and consumption.
    for(unsigned stage=0;stage<3;++stage) {
        CoordinatedPage h({960,540,960,540,1});
        h.bridge.reset_scene_timeline(0);
        draw_root_meters(h.f);
        const auto first=h.submit();
        h.bridge.shown_scene(0,first.frame);
        assert(h.ack(first));h.drain();
        assert(page::pointer_shown_through==first.frame);
        const auto next=h.submit();
        assert(next.generation==first.generation);
        if(stage==0)h.bridge.shown_scene(0,next.frame);
        const auto click=h.click_row(first,0);
        if(stage==1)h.bridge.shown_scene(0,next.frame);
        assert(h.bridge.submit(click,ps2::pc_frame));
        if(stage==2)h.bridge.shown_scene(0,next.frame);
        if(!stage) {assert(h.ack(next));h.drain();}
        h.f.update();page::HostRequest request;
        assert(page::host_take(request) && request.command==page::Command::begin);
        assert(!page::host_take(request));
        h.bridge.reset_scene_timeline(0);
    }

    // A changed action map, a new value, resize or an unproved source
    // viewport must not inherit the previous page's click in that gap.
    for(unsigned change=0;change<4;++change) {
        CoordinatedPage h;
        h.bridge.reset_scene_timeline(0);
        const auto first=h.submit();
        h.bridge.shown_scene(0,first.frame);
        assert(h.ack(first));h.drain();
        const auto click=h.click_row(first,0);
        assert(h.bridge.submit(click,ps2::pc_frame));
        if(change==0)h.f.host.section=page::Section::audio;
        if(change==1)++h.f.host.fps;
        if(change==2) {
            auto resized=h.f.display;
            ++resized.revision;resized.drawable_width+=80;h.f.publish(resized);
        }
        page::host_publish(h.f.host);
        const auto next=h.submit(change!=3);
        assert(change==3 || next.generation!=first.generation);
        h.bridge.shown_scene(0,next.frame);
        h.no_dispatch();
        assert(!h.bridge.submit(click,ps2::pc_frame));
        assert(h.ack(next));h.drain();
        h.f.update();page::HostRequest request;
        assert(!page::host_take(request));
        h.bridge.reset_scene_timeline(0);
    }
    {
        // Hover keeps row actions in the same generation, but the moved
        // arrows need their own receipt before the new image can take input.
        CoordinatedPage h;
        h.bridge.reset_scene_timeline(0);
        const auto first=h.submit();
        h.bridge.shown_scene(0,first.frame);
        assert(h.ack(first));h.drain();
        const auto [x,y]=Fixture::center(first.bounds[1]);
        h.bridge.hover_window(ps2::pc_frame,x,y,{0,0,65536,65536},first.viewport);
        assert(!h.dispatched.empty() && h.bridge.submit(h.dispatched.back(),ps2::pc_frame));
        h.f.update();
        const auto next=h.submit();
        assert(next.generation==first.generation && next.arrow_row!=first.arrow_row);
        h.bridge.shown_scene(0,next.frame);
        h.no_dispatch();
        assert(h.ack(next));h.drain();
        h.activate(next,1,page::Command::fullscreen);
        h.bridge.reset_scene_timeline(0);
    }

    // Escape waits for a preceding mouse edit and then for the save result.
    // A real focus boundary drops the same pending key instead of replaying it.
    for(bool focus_lost:{false,true}) {
        CoordinatedPage h;
        auto &keyboard=desktop_input::keyboard_navigation();
        const auto p=h.submit();
        assert(!keyboard.request_settings_finish(h.bridge.environment()));
        assert(h.ack(p));h.drain();
        const auto click=h.click_row(p,3);
        assert(h.bridge.submit(click,ps2::pc_frame));
        h.f.update();page::HostRequest edit,finish;
        assert(page::host_take(edit) && edit.command==page::Command::fps);
        assert(!h.bridge.submit(click,ps2::pc_frame));
        assert(keyboard.request_settings_finish(h.bridge.environment()));
        h.f.update();assert(!page::host_take(finish));
        if(focus_lost) {
            auto environment=h.bridge.environment();environment.focused=false;
            h.bridge.publish_environment(environment);
            environment.focused=true;h.bridge.publish_environment(environment);
        }
        assert(page::host_complete(edit,h.f.host,true));h.f.update();h.f.update();
        const auto header=h.f.header;
        assert(page::read<std::uint32_t>(header+12)==2);
        if(focus_lost) {
            assert(!page::host_take(finish));
            continue;
        }
        assert(page::host_take(finish) && finish.command==page::Command::finish);
        assert(page::host_complete(finish,h.f.host,true));h.f.update();
        assert(page::read<std::uint32_t>(header+12)==1 && !page::pointer_live());
        assert(!keyboard.request_settings_finish(h.bridge.environment()));
    }

    // A successful image with a different viewport cannot admit coordinates
    // or retain queued clicks. Source keyboard ownership survives until a
    // fresh matching native image restores pointer input, including at QHD/DPI.
    for(const auto d:{displays[2],displays[3]}) {
        CoordinatedPage h(d,true);
        at1::camera::publish_x_scale(.8f);
        const auto wide=h.submit();assert(h.ack(wide));h.drain();
        const auto old_click=h.click_row(wide,0);
        const auto p=h.submit();assert(p.bounds==wide.bounds);
        assert(h.ack(p,true,false));
        at1::camera::publish_x_scale(.5f); // resize/aspect can advance before the ACK is processed
        h.drain();assert(h.keys()&&!page::pointer_surface);h.no_dispatch();
        assert(!h.bridge.submit(old_click,ps2::pc_frame));
        const auto fresh=h.submit();assert(h.ack(fresh));h.drain();
        h.activate(fresh,0,page::Command::resolution);
        at1::camera::publish_x_scale(.75f);
    }
    // An unproved or mismatched viewport in either requested aspect does not
    // grant a pointer. A successful source ACK can still admit the keys.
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
        // Keyboard-only admission includes the child page's Escape scope.
        // An unsuccessful presentation must not grant that scope.
        for(bool shown:{false,true}) {
            CoordinatedPage h;
            auto &keyboard=desktop_input::keyboard_navigation();
            const auto p=h.submit(false);
            assert(h.ack(p,shown,false));h.drain();h.no_dispatch();
            assert(!page::pointer_surface && h.keys()==shown);
            assert(keyboard.request_settings_finish(h.bridge.environment())==shown);
            h.f.update();page::HostRequest finish;
            assert(page::host_take(finish)==shown);
            if(shown)assert(finish.command==page::Command::finish);
        }
    }
    {
        CoordinatedPage h;const auto first=h.submit(),second=h.submit();
        auto unknown=second;++unknown.frame;assert(!h.ack(unknown));h.blocked();
        assert(h.ack(second));assert(!h.ack(first));h.drain();
        assert(page::pointer_shown.frame==second.frame);
        h.activate(second,3,page::Command::fps);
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

    // The root publishes meter positions from its immutable native page, and
    // the added PC entry remains aligned with the source scene.
    for(bool wide:{false,true}) {
        CoordinatedPage h({1920,1080,1920,1080,1},wide);draw_root_meters(h.f);
        const auto p=h.submit();assert(p.root);assert(h.ack(p));h.drain();
        const auto button=h.f.header+page::root_offset;
        assert(page::read<std::uint32_t>(button)==button);
        const auto display_x=[&](int x){return wide ? 80*96+72*x : 96*x;};
        // This fixture enters from the campaign, where the PC button
        // shares its row with the desktop exit instead of being centered.
        assert(p.page->model.exit_available);
        const int left=179+98,exit=179+222,top=52+319;
        assert(p.bounds[0]==(std::array{display_x(left),top*page::pointer_units,
                                       display_x(left+118),(top+30)*page::pointer_units}));
        assert(p.bounds[1]==(std::array{display_x(exit),top*page::pointer_units,
                                       display_x(exit+182),(top+30)*page::pointer_units}));
        for(unsigned i=0;i<2;++i) {
            const auto &meter=p.original[18+i];assert(meter.shown);
            const auto x=[&](int gs){return wide?(80*64+gs*48):gs*64;};
            assert(meter.bounds64==(std::array{x(207),int(150+i*30)*64,x(289),int(160+i*30)*64}));
        }
        const auto [x,y]=Fixture::center(p.original[19].bounds64,64);
        assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        const auto event=h.dispatched.back();
        assert(event.command.action==desktop_input::PointerAction::position&&event.command.target==5);
        assert(h.bridge.submit(event,ps2::pc_frame));
        const auto meter=page::pointer_take();
        assert(meter&&meter->row==4&&!meter->cancel&&meter->step==1&&meter->level==50);
        draw_root_meters(h.f);const auto fresh=h.submit();assert(h.ack(fresh));h.drain();
        assert(h.bridge.submit(h.click_row(fresh,0),ps2::pc_frame));
        const auto entry=page::pointer_take();
        assert(entry&&entry->row==6&&!entry->cancel);
        if(wide) {
            draw_root_meters(h.f);const auto mismatched=h.submit();assert(h.ack(mismatched,true,false));h.drain();
            assert(!page::pointer_surface&&h.keys());h.no_dispatch();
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
        state.handle(e,true,true,ps2::pc_frame);assert(h.dispatched.empty());
        e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,true,ps2::pc_frame);
        assert(!page::pointer_surface&&h.keys());
        const auto fresh=h.submit();assert(h.ack(fresh));h.drain();
        const auto [fx,fy]=Fixture::center(fresh.bounds[0]);
        e.type=SDL_MOUSEBUTTONDOWN;e.button.x=fx*1280/65536;e.button.y=fy*720/65536;
        state.handle(e,true,true,ps2::pc_frame);assert(h.dispatched.size()==1);
        assert(h.bridge.submit(h.dispatched.back(),ps2::pc_frame));
        h.f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==page::Command::resolution&&request.step==1);
    }
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"System PC SDL PASS: viewport mismatch, focus/suppression and fresh native recovery\n";
#endif
    std::cout<<"System PC Coordinator PASS: source scene, viewport/DPI, ACK lifetime, root entry and meter packets\n";
}
