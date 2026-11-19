// Actual PC producer -> Coordinator submission -> render ACK -> PointerBridge
// -> native page command. Only guest RAM, raster, and presentation are fixtures.
#include "native_pc_window_fixture.hpp"
#include "../native/at1_desktop_pointer.cpp"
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
        coordinator.frame_boundary(ram());
        assert(page::draw_native_list(f.cpu,f.binding)==2);
        const auto p=page::pointer_draw;
        ++ps2::pc_frame;
        coordinator.on_frame_submitted(ram(),ps2::pc_frame,source_viewport_matches);
        assert(p.frame==ps2::pc_frame);
        return p;
    }
    bool ack(const page::PointerSnapshot &p,bool success=true,bool modal=true,bool renderer_viewport_matches=true) {
        bool accepted=false;
        std::thread render([&]{
            if(modal)ui::record_presented({p.frame,p.viewport,p.epoch},success);
            accepted=coordinator.on_frame_presented(p.frame,success,renderer_viewport_matches);
        });
        render.join();return accepted;
    }
    void drain(){coordinator.frame_boundary(ram());}
    bool keys(){return desktop_input::keyboard_navigation().active(ps2::pc_frame,bridge.environment());}
    void blocked() {
        assert(!page::pointer_surface&&!keys());
        const auto before=dispatched.size();
        assert(!bridge.click(ps2::pc_frame,32768,32768,false).generation);
        assert(dispatched.size()==before);
    }
    void activate(const page::PointerSnapshot &p,unsigned row,page::Command command) {
        const auto r=p.logical_bounds[row];
        // Choose a point in the right third, so fitted-scene normalization
        // cannot accidentally equal whole-window normalization at the center.
        const auto d=p.canvas_space.display;
        const int x=int((r.left*.25+r.right*.75)*d.client_width/p.canvas_space.width);
        const int y=int((r.top+r.bottom)*.5*d.client_height/p.canvas_space.height);
        const auto n=dispatched.size();
        const auto result=bridge.click_window(ps2::pc_frame,x,y,
            {d.client_width/3,d.client_height/3,d.client_width/3,d.client_height/3},d.revision,false);
        assert(result.owned&&result.generation&&!result.buttons&&dispatched.size()==n+1);
        const auto event=dispatched.back();
        assert(event.space==desktop_input::PointerSpace::native_canvas);
        assert(event.command.x==int(std::int64_t(x)*65536/d.client_width));
        assert(event.command.y==int(std::int64_t(y)*65536/d.client_height));
        assert(event.command.presented_frame==p.frame&&event.viewport_revision==d.revision);
        assert(bridge.submit(event,ps2::pc_frame));
        f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==command&&request.step==1);
        assert(page::host_complete(request,f.host,true));f.update();
        assert(!page::host_take(request));
    }
};
}

int main() {
    // The source game picture can have a different aspect; native PC rows
    // still use their captured whole-window/DPI contract and modal receipt.
    const std::array<coords::DisplayMetrics,4> displays{{{1920,1080,1920,1080,1},
        {1440,1080,1440,1080,2},{1280,720,2560,1440,3},{1280,720,1600,900,4}}};
    for(const auto display:displays)for(bool wide:{false,true}) {
        CoordinatedPage h(display,wide);
        auto p=h.submit(false);assert(p.native_canvas&&!p.root);
        assert(h.coordinator.owner()==ps2::at1_desktop_pointer::Owner::pc_page);
        h.blocked();assert(h.ack(p));h.blocked(); // render only queues an ACK
        h.drain();assert(page::pointer_surface&&h.keys());
        h.activate(p,0,page::Command::resolution);
    }

    // A queued 16:9 scene can be refused by native scene admission and shown
    // as the original 4:3 image. That render-thread verdict must not revoke an
    // independently successful full-window modal or its keyboard ownership.
    for(bool source_matches:{false,true})for(bool renderer_matches:{false,true}) {
        CoordinatedPage h({1920,1080,1920,1080,1},true);
        const auto p=h.submit(source_matches);
        assert(h.ack(p,true,true,renderer_matches));h.drain();
        assert(page::pointer_surface&&h.keys());
        h.activate(p,0,page::Command::resolution);
    }

    // A game ACK, HUD ticket with the same tuple, wrong owner/frame, or failed
    // native present cannot manufacture the required modal presentation.
    for(unsigned failure=0;failure<6;++failure) {
        CoordinatedPage h;const auto p=h.submit(false);
        if(failure==1)ui::record_presented({p.frame,p.viewport,p.epoch,ui::Layer::hud},true);
        if(failure==2)ui::record_presented({p.frame,p.viewport,p.epoch+1},true);
        if(failure==3)ui::record_presented({p.frame+1,p.viewport,p.epoch},true);
        if(failure==4)ui::record_presented({p.frame,p.viewport,p.epoch},false);
        if(failure==5)ui::record_presented({p.frame,p.viewport,p.epoch},true);
        assert(h.ack(p,failure!=5,false));h.drain();h.blocked();
        // Later receipt alone cannot revive a consumed/failed game ACK.
        ui::record_presented({p.frame,p.viewport,p.epoch},true);
        assert(!h.ack(p));h.drain();h.blocked();
        const auto next=h.submit(false);assert(h.ack(next));h.drain();
        assert(page::pointer_shown.frame==next.frame);
        h.activate(next,1,page::Command::fullscreen);
    }

    // ACKs can be deferred across one additional submission. An unsubmitted,
    // retired, out-of-order or too-old frame never authorizes the current row.
    {
        CoordinatedPage h;const auto first=h.submit(false),second=h.submit(false);
        auto unknown=second;++unknown.frame;assert(!h.ack(unknown));h.blocked();
        assert(h.ack(second));assert(!h.ack(first));h.drain();
        assert(page::pointer_shown.frame==second.frame);
        h.activate(second,2,page::Command::fps);
    }
    {
        CoordinatedPage h;const auto p=h.submit(false);assert(h.ack(p));
        ps2::pc_frame+=3;h.drain();h.blocked();
    }
    // Renderer invalidation between enqueue and EE drain retires the proof.
    {
        CoordinatedPage h;const auto p=h.submit(false);assert(h.ack(p));
        ui::reset_presented();h.drain();h.blocked();
    }

    // Resize/focus/replay/load revocation while ACK is queued cannot reuse old
    // pixels or commands. Test raw metrics separately without changing the
    // renderer's receipt, including a maliciously reused revision number.
    for(unsigned change=0;change<8;++change) {
        CoordinatedPage h;const auto p=h.submit(false);assert(h.ack(p));
        auto environment=h.bridge.environment();
        if(change<4) {
            switch(change) {
                case 0:++environment.client_width;break;
                case 1:++environment.client_height;break;
                case 2:++environment.drawable_width;break;
                case 3:++environment.drawable_height;break;
            }
            h.bridge.publish_environment(environment);
            assert(ui::presented(p.frame,p.viewport,p.epoch));
        } else if(change==4) {
            auto resized=h.f.display;++resized.revision;resized.drawable_width+=80;h.f.publish(resized);
        } else if(change==5) {
            environment.focused=false;h.bridge.publish_environment(environment);
        } else if(change==6) {
            page::pointer_reset(); // source owner retired, even if address reused
        } else h.coordinator.cancel(); // runtime's pre-load/reset/replay hook
        h.drain();h.blocked();assert(!h.ack(p));
    }

    // A host click waiting in the common queue is discarded on raw geometry
    // change, and an already queued page command is rechecked by its consumer.
    for(bool deferred:{false,true}) {
        CoordinatedPage h;const auto p=h.submit(false);assert(h.ack(p));h.drain();
        const auto [x,y]=h.f.center(p,0);assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        const auto event=h.dispatched.back();
        if(!deferred)assert(h.bridge.submit(event,ps2::pc_frame));
        auto environment=h.bridge.environment();++environment.drawable_width;
        h.bridge.publish_environment(environment);
        if(deferred)assert(!h.bridge.submit(event,ps2::pc_frame));
        h.f.update();page::HostRequest request;assert(!page::host_take(request));
        h.blocked();
    }

    // The exception is specifically a modern child. A source child still
    // requires source-aspect proof and publishes the original coordinate space.
    for(bool source_matches:{false,true})for(bool renderer_matches:{false,true}) {
        CoordinatedPage h;ui::install(nullptr);const auto p=h.submit(source_matches);
        assert(!p.native_canvas&&!p.root&&legacy_calls);
        assert(h.ack(p,true,false,renderer_matches));h.drain();
        if(!source_matches||!renderer_matches){h.blocked();continue;}
        const auto r=page::pointer_shown.bounds[0];
        const int x=int(std::int64_t(r[0]+r[2])*65536/(2*page::pointer_units*640));
        const int y=int(std::int64_t(r[1]+r[3])*65536/(2*page::pointer_units*448));
        assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        assert(h.dispatched.back().space==desktop_input::PointerSpace::source_scene);
        assert(h.bridge.submit(h.dispatched.back(),ps2::pc_frame));
        h.f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==page::Command::resolution);
    }
    // Installing the modern renderer does not change the appended entry in the
    // original System root: that entry and its hit map remain source-adapted.
    for(bool wide:{false,true})for(bool source_matches:{false,true})for(bool renderer_matches:{false,true}) {
        CoordinatedPage h({1920,1080,1920,1080,1},wide);
        auto &f=h.f;f.binding.widget_bytes=47*48;
        const auto label=f.header+page::root_offset+f.binding.widget_bytes;
        page::write(f.header+12,1u);page::write(Fixture::owner,f.header+page::root_offset);
        page::text_widget(label,f.header,9,f.binding);page::write(label+48,0u);
        page::string(f.header,9,"  PC settings");f.cpu.r[16].d[0]=label;
        const auto p=h.submit(source_matches);assert(p.root&&!p.native_canvas&&legacy_calls&&!calls);
        assert(h.ack(p,true,false,renderer_matches));h.drain();
        if(!source_matches||!renderer_matches){h.blocked();continue;}
        const auto r=p.bounds[0];
        const int x=int(std::int64_t(r[0]+r[2])*65536/(2*page::pointer_units*640));
        const int y=int(std::int64_t(r[1]+r[3])*65536/(2*page::pointer_units*448));
        assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        assert(h.dispatched.back().space==desktop_input::PointerSpace::source_scene);
        assert(h.bridge.submit(h.dispatched.back(),ps2::pc_frame));
        unsigned row=99;bool cancel=true;
        assert(page::pointer_take(row,cancel)&&row==0&&!cancel);
    }
#ifdef AT1_PC_WINDOW_SDL
    // Actual SDL event queue and production State run through a complete focus
    // loss/gain or menu cycle before Coordinator reads the host again.
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME queued native ACK lifecycle",0,0,1280,720,0);assert(window);
    for(unsigned boundary=0;boundary<3;++boundary) {
        CoordinatedPage h;
        desktop_input::State state;state.bind(window);state.set_focus(true);state.publish_environment(false,true);
        const auto first=h.submit(false);assert(h.ack(first));h.drain();
        const auto [x,y]=h.f.center(first,0);assert(h.bridge.click(ps2::pc_frame,x,y,false).generation);
        const auto old_click=h.dispatched.back(); // waits in the common action queue
        const auto pending=h.submit(false);assert(h.ack(pending)); // waits in render ACK mailbox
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
        assert(ui::display().revision==after.viewport_revision);
        assert(!ui::presented(pending.frame,pending.viewport,pending.epoch));
        assert(!h.bridge.submit(old_click,ps2::pc_frame));
        h.drain();h.blocked();assert(!h.ack(pending));
        const auto fresh=h.submit(false);assert(h.ack(fresh));h.drain();
        h.activate(fresh,0,page::Command::resolution);
    }
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"modern PC SDL lifecycle PASS: focus loss+gain, suppress, host gate, stale queued ACK/dispatch and fresh recovery\n";
#endif
    std::cout<<"modern PC Coordinator PASS: full-window space, modal-only receipt, queued ACK, raw metrics, focus/reset, source fallback\n";
}
