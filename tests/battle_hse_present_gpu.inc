// Included after the real gpu.cpp and the reusable portion of the HSE fixture.
// Minimal Xlib ABI for the private bare Xvfb server; no desktop or game launch.
extern "C" {
struct _XDisplay;
struct _XImage;
_XDisplay *XOpenDisplay(const char *);
int XCloseDisplay(_XDisplay *);
unsigned long XDefaultRootWindow(_XDisplay *);
unsigned long XCreateSimpleWindow(_XDisplay *,unsigned long,int,int,unsigned,unsigned,unsigned,unsigned long,unsigned long);
int XMapWindow(_XDisplay *,unsigned long);
int XDestroyWindow(_XDisplay *,unsigned long);
int XSync(_XDisplay *,int);
_XImage *XGetImage(_XDisplay *,unsigned long,int,int,unsigned,unsigned,unsigned long,int);
unsigned long XGetPixel(_XImage *,int,int);
int XDestroyImage(_XImage *);
}

namespace ps2 {
std::vector<std::pair<std::uint64_t,bool>> window_acks;
void native_pointer_presented(std::uint64_t token,bool ok,bool matches) {
    assert(token && matches);window_acks.emplace_back(token,ok);
}
void native_pointer_presented(std::uint64_t token,bool ok){assert(token);window_acks.emplace_back(token,ok);}
std::uint32_t video_options(){return 0;}
}
namespace ps2::gs::gpu {
namespace {
using namespace hse_midpoint;
constexpr unsigned dw=640,dh=480;
constexpr unsigned ox=170,oy=118,ow=10,oh=24;
constexpr std::uint32_t occluder=0xffaa3965;

void plate(unsigned x,unsigned y,unsigned w,unsigned h,std::uint32_t color) {
    // Exercise the real GS image-upload command builder and shader.
    State s{};
    s.bitbltbuf=(std::uint64_t(midpoint_fixture::fbp)<<32)|(std::uint64_t(midpoint_fixture::fbw)<<48);
    s.trxpos=(std::uint64_t(x)<<32)|(std::uint64_t(y)<<48);
    s.trxreg=w|(std::uint64_t(h)<<32);
    const Words data(std::size_t(w)*h,color);
    g_cache_seen.clear(); // each fixture plate is an inline, owned transfer
    image_begin(s);image_data(reinterpret_cast<const std::uint8_t *>(data.data()),data.size()*4);
    flush_all();submit();
}

struct Window {
    _XDisplay *display=XOpenDisplay(nullptr);
    unsigned long window{};
    Window(){
        assert(display);
        window=XCreateSimpleWindow(display,XDefaultRootWindow(display),0,0,dw,dh,0,0,0);
        assert(window);XMapWindow(display,window);XSync(display,0);
    }
    ~Window(){XDestroyWindow(display,window);XCloseDisplay(display);}
    Words read() {
        XSync(display,0);
        auto *img=XGetImage(display,window,0,0,dw,dh,~0ul,2); // ZPixmap on 24-bit Xvfb
        assert(img);
        Words out(dw*dh);
        for(unsigned y=0;y<dh;++y)for(unsigned x=0;x<dw;++x) {
            const auto p=XGetPixel(img,x,y);
            out[y*dw+x]=0xff000000u|((p&0xff0000u)>>16)|(p&0xff00u)|((p&0xffu)<<16);
        }
        XDestroyImage(img);
        return out;
    }
};

bool live_claims(const Pose &a,const Pose &b) {
    // Fixture owns a single actor/resource/camera generation. A real owner must
    // also recheck those leases here, not substitute equality of pointers.
    std::lock_guard lock(hse::mutex);
    return hse::slot(a.slot.sealed.packet_id).sealed==a.slot.sealed &&
           hse::slot(b.slot.sealed.packet_id).sealed==b.slot.sealed;
}

void run_window(const Sources &sources,const char *output) {
    Window window;
    const SurfaceTarget target{SurfaceTarget::X11,window.display,window.window,nullptr,dw,dh};
    assert(init(Mode::primary,&target) && attach_surface(target));
    assert(g_scale==1 && g_tile==16 && g_replay_verify && g_midpoint_repeat_enabled);
    host_presentation::boundary.configure(120);
    set_scheduled_presentation(true);
    // Poison initial framebuffer (not the full-field plate) so an omitted
    // background or residual endpoint actor cannot compare equal by accident.
    auto vram=seed_vram();
    for(unsigned y=0;y<dh;++y)for(unsigned x=0;x<dw;++x)
        vram[address32(midpoint_fixture::fbp,midpoint_fixture::fbw,x,y)/4]=0xeded89af;
    wgpuQueueWriteBuffer(g_queue,g_vram,0,vram.data(),vram.size()*4);
    const Words clut(wgpuBufferGetSize(g_clut)/4);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,clut.data(),clut.size()*4);
    bench_start();assert(g_replay && g_replay->ready() && g_bench.capturing);
    const DisplaySource src{midpoint_fixture::fbp,midpoint_fixture::fbw,PSMCT32,0,0,dw,dh,false,{}};
    const std::string mode=std::getenv("AT1_HSE_PRESENT_CASE");
    auto frame=[&](unsigned i,bool full) {
        auto &s=sources[i];
        plate(0,0,dw,full?dh:dh-1,midpoint_fixture::backdrop);
        const auto serial=g_serial;
        g_clut_slot=0;g_current_clut={};
        midpoint_fixture::draw_source(s,true,false);
        flush_all();submit();
        plate(ox,oy,ow,oh,occluder);
        host_presentation::boundary.ee_vblank();
        assert(present(src,s.frame+1,0) && wait_gpu());
        assert(!g_replay_refusal);
        Pose pose{.serial=serial, .ownership={s.frame,1,2,3,14},
                  .projection={midpoint_fixture::ofx,midpoint_fixture::ofy,midpoint_fixture::width,midpoint_fixture::height}};
        std::lock_guard lock(hse::mutex);
        for(const auto &slot:hse::slots)if(slot.raster[0].submission==serial && hse::current(slot.sealed)) {
            assert(!pose.slot.sealed.packet_id);pose.slot=slot;
        }
        assert(pose.slot.result.count==2);
        return pose;
    };
    const auto deadline=[&](const Words &prior) {
        const auto before=host_presentation::boundary.snapshot();
        while(!host_presentation::boundary.ready())std::this_thread::sleep_for(std::chrono::milliseconds(1));
        assert(present_again()); // explicitly the synchronous present lane
        assert(wait_gpu());
        const auto after=host_presentation::boundary.snapshot();
        assert(after.presents==before.presents+1 && after.failed==before.failed && after.ee==before.ee);
        // Wait for the X server to expose the image submitted to the real
        // surface; a C API Success alone doesn't establish displayed pixels.
        for(unsigned attempt=0;attempt<100;++attempt) {
            auto image=window.read();
            if(image!=prior)return image;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        assert(false && "native drawable never changed");return Words{};
    };

    auto a=frame(0,true);
    assert(g_bench.subs.size()==4);
    g_bench.capturing=false;
    const auto older=deadline(Words(dw*dh,0xff000000));
    assert((window_acks==decltype(window_acks){{sources[0].frame+1,true}}));
    g_bench.capturing=true;
    auto b=frame(1,mode!="missing-plate");
    g_bench.capturing=false;
    assert(g_bench.subs.size()==8);
    const std::span<const BenchSubmit> frames(g_bench.subs);
    const auto left=frames.first(4),right=frames.last(4);
    a.sub=&left[1];b.sub=&right[1];
    const auto make=[&]{return prepare(left,right,a,b,live_claims);};
    assert(qualify(a)==Reject::ok && qualify(b)==Reject::ok);
    const auto after_two_frames=host_presentation::boundary.snapshot();
    assert(after_two_frames.ee==2 && after_two_frames.presents==1 && g_pending_present_frame==sources[1].frame+1);
    Words middle;
    if(mode=="missing-plate") {
        assert(make()==PresentResult::scene && !g_owned_midpoint.group);
    } else {
        assert(mode=="qualified");
        ++b.ownership.actor;assert(make()==PresentResult::geometry);--b.ownership.actor;
        ++b.ownership.resource;assert(make()==PresentResult::geometry);--b.ownership.resource;
        auto &surrounding=g_bench.subs[6].arena[0];
        surrounding^=1;assert(make()==PresentResult::scene);surrounding^=1;
        auto &fog=g_bench.subs[5].params.back();
        fog^=1;assert(make()==PresentResult::geometry);fog^=1;
        const auto prior_floor=at1_scene_provenance::minimum_serial.load();
        // Refuse if a continuity lease retires at the first queue boundary.
        const auto retire=+[](const Pose &,const Pose &){ static unsigned calls=0;return ++calls==1; };
        assert(prepare(left,right,a,b,retire)==PresentResult::source && !g_owned_midpoint.group);
        assert(at1_scene_provenance::minimum_serial.load()==prior_floor);
        assert(host_presentation::boundary.snapshot().presents==1 && window_acks.size()==1);
        const auto armed=make();
        std::fprintf(stderr,"[hse-fixture] prepare=%u\n",unsigned(armed));
        assert(armed==PresentResult::armed && !g_replay && g_owned_midpoint.group);
        middle=deadline(older);
        assert(window_acks.size()==1 && g_pending_present_frame==sources[1].frame+1 && !g_owned_midpoint.group);
    }
    const auto newer=deadline(middle.empty()?older:middle);
    assert((window_acks==decltype(window_acks){{sources[0].frame+1,true},{sources[1].frame+1,true}}));
    const auto final=host_presentation::boundary.snapshot();
    assert(final.ee==2 && final.presents==(middle.empty()?2:3) && final.failed==0);
    assert(!g_pending_present_frame && !g_present_inflight);
    if(middle.empty())write_pixels(output,{&older,&newer});
    else write_pixels(output,{&older,&middle,&newer});
    reset_presentation();
    wgpuSurfaceUnconfigure(g_surface);wgpuSurfaceRelease(g_surface);g_surface=nullptr;
    std::printf("PASS real X11/WebGPU present: case=%s source=%llu/%llu source_ticks=%llu native_presents=%llu source_acks=%zu\n",mode.c_str(),
                static_cast<unsigned long long>(sources[0].frame+1),static_cast<unsigned long long>(sources[1].frame+1),
                static_cast<unsigned long long>(final.ee),static_cast<unsigned long long>(final.presents),window_acks.size());
}
}
}
void battle_midpoint::run(const std::array<Source,3> &sources,const char *output) {
    ps2::gs::gpu::run_window(sources,output);
}
