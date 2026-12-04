// Production GPU staging, with an in-memory WebGPU transport. No real GPU.
#include <at1/hal.h>
#include "at1_window_ui.hpp"
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
#include <mutex>

namespace ui=at1::window_ui;
struct At1HalBufferImpl { std::vector<std::uint8_t> bytes; };
struct At1HalDescriptorSetImpl {};
namespace {
std::uint64_t bytes_written=0, creates=0, writes=0;
bool fail_group=false;
At1HalSubmissionIndex completed_submission{};
}
extern "C" At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *d) {
    ++creates;return new At1HalBufferImpl{std::vector<std::uint8_t>(d->size)};
}
extern "C" void at1HalBufferRelease(At1HalBuffer b) {delete b;}
extern "C" At1HalDescriptorSet at1HalDeviceCreateDescriptorSet(At1HalDevice,const At1HalDescriptorSetDescriptor *) {
    return fail_group?nullptr:new At1HalDescriptorSetImpl;
}
extern "C" void at1HalDescriptorSetRelease(At1HalDescriptorSet g) {delete g;}
extern "C" void at1HalUploadBuffer(At1HalDevice,At1HalBuffer b,std::uint64_t off,const void *data,std::size_t bytes) {
    assert(bytes && !(bytes%4) && !(off%4) && off<=b->bytes.size() && bytes<=b->bytes.size()-off);
    std::memcpy(b->bytes.data()+off,data,bytes);bytes_written+=bytes;++writes;
}
extern "C" At1HalSubmissionIndex at1HalDeviceGetCompletedSubmissionIndex(At1HalDevice) {
    return completed_submission;
}
#include "window_hud_upload_types.inc"
namespace {
ui::Pictures<WindowLayer> g_window_pictures;
WindowLayer::Pool g_window_payload_pool;
enum class Mode { primary };
constexpr auto g_mode=Mode::primary;
const auto g_device=reinterpret_cast<At1HalDevice>(1);
const auto g_surface=reinterpret_cast<At1HalSurface>(1);
At1HalDescriptorSetLayout g_window_layout=nullptr;
std::atomic<bool> g_device_lost=false;
unsigned g_surface_width=1920,g_surface_height=1080;
struct {std::uint64_t maxBufferSize=1<<20,maxStorageBufferBindingSize=1<<20;} g_video_limits;
At1HalRenderPipeline g_window_pipeline=nullptr;
}
#include "window_hud_upload_functions.inc"

static void seal_source(std::uint64_t frame) {
#include "window_hud_present_seal.inc"
}

int main() {
    ui::publish_display({1920,1080,1920,1080,11});
    auto canvas=[](std::uint64_t frame,ui::Layer mode=ui::Layer::hud) {
        ui::Canvas c;c.space=ui::space();c.frame=frame;c.owner_epoch=19;c.layer=mode;return c;
    };
    auto append=[](ui::Canvas &c) {
        ui::ImageQuad q;
        const double x=double(c.images.size()*3);
        q.bounds={x,0,x+3,3};q.width=q.height=8;
        q.pixels.assign(64,0xffabcdefu+std::uint32_t(c.images.size()));
        c.images.push_back(std::move(q));
    };
    auto check_payload=[](const WindowLayer &layer,const ui::Packet &expected) {
        const auto draw_bytes=expected.draws.size()*sizeof(ui::Draw);
        const auto atlas_bytes=expected.atlas.size()*sizeof(std::uint32_t);
        assert(layer.packet.draws==expected.draws && layer.packet.atlas==expected.atlas);
        assert(layer.gpu->draws->bytes.size()>=draw_bytes && layer.gpu->atlas->bytes.size()>=atlas_bytes);
        assert(!std::memcmp(layer.gpu->draws->bytes.data(),expected.draws.data(),draw_bytes));
        const auto atlas_words=expected.atlas.flatten();
        assert(!std::memcmp(layer.gpu->atlas->bytes.data(),atlas_words.data(),atlas_bytes));
    };

    auto hud=canvas(20);
    append(hud);
    const char *failure=nullptr;
    assert(!draw_window_ui(hud,&failure) && !std::strcmp(failure,"window-pipeline-unavailable"));
    assert(!creates && !writes);
    g_window_pipeline=reinterpret_cast<At1HalRenderPipeline>(1);
    hud.images.clear();
    std::uint64_t naive=0,naive_creates=0;
    for(unsigned i=0;i<48;++i) {
        append(hud);
        ui::Packet expected;assert(ui::encode(hud,expected));
        naive+=16+expected.draws.size()*sizeof(ui::Draw)+expected.atlas.size()*sizeof(std::uint32_t);
        naive_creates+=3;
        const auto before_bytes=bytes_written,before_creates=creates,before_writes=writes;
        if(i==1)fail_group=true; // proven in-capacity extension never allocates/binds
        assert(draw_window_ui(hud,nullptr));
        if(i==1) {
            assert(creates==before_creates && writes==before_writes+2);
            assert(bytes_written-before_bytes==sizeof(ui::Draw)+64*sizeof(std::uint32_t));
        }
        fail_group=false;
        // Query the pending state only with a valid strict extension.
        expected.draws.push_back({});const auto *pending=g_window_pictures.pending_hud(expected);
        expected.draws.pop_back();assert(pending);check_payload(*pending,expected);
    }
    assert(bytes_written<naive/4 && creates<naive_creates/4);
    std::cout<<"48 HUD images: "<<bytes_written<<" vs "<<naive<<" upload bytes; "
             <<creates<<" vs "<<naive_creates<<" buffer allocations\n";

    // Force an allocation miss to exercise allocation-failure behavior,
    // independently of which capacity the warm pool happens to retain.
    g_window_payload_pool.clear();
    auto replacement=hud;
    append(replacement);
    replacement.images[0].pixels[0]=0; // forged prefix must not mutate old pending
    fail_group=true;
    const auto before_refusal=bytes_written;
    assert(!draw_window_ui(replacement,nullptr));fail_group=false;
    assert(bytes_written==before_refusal); // never upload a payload without a usable binding
    auto limited=hud;append(limited);
    auto previous_limit=g_video_limits.maxStorageBufferBindingSize;
    g_video_limits.maxStorageBufferBindingSize=4;
    const auto before_limit=bytes_written;
    assert(!draw_window_ui(limited,nullptr));assert(bytes_written==before_limit);
    g_video_limits.maxStorageBufferBindingSize=previous_limit;

    g_window_pictures.seal(20);auto shown=g_window_pictures.shown(ui::display())[0];assert(shown);
    ui::Packet expected;assert(ui::encode(hud,expected));check_payload(*shown,expected);
    expected.draws.push_back({});assert(!g_window_pictures.pending_hud(expected));
    const auto retired_creates=creates, retired_writes=writes;
    append(hud);assert(!draw_window_ui(hud,nullptr));
    assert(creates==retired_creates && writes==retired_writes);
    expected.draws.pop_back();check_payload(*shown,expected);
    g_window_pictures.seal(20);assert(g_window_pictures.shown(ui::display())[0]==shown);

    auto next=canvas(21);append(next);assert(draw_window_ui(next,nullptr));
    auto modal=canvas(21,ui::Layer::modal);append(modal);assert(draw_window_ui(modal,nullptr));
    g_window_pictures.seal(21);
    const auto layers=g_window_pictures.shown(ui::display());
    assert(layers[0]&&layers[1]&&layers[0]->gpu->atlas!=shown->gpu->atlas);check_payload(*shown,expected);
    // Same image on a new source: fresh ownership/ticket, no new buffers or writes.
    next.frame=modal.frame=22; ++next.owner_epoch; ++modal.owner_epoch;
    const auto allocations=creates, written=bytes_written;
    fail_group=true;
    assert(draw_window_ui(next,nullptr) && draw_window_ui(modal,nullptr));
    assert(creates==allocations && bytes_written==written);
    auto altered=modal;altered.images[0].pixels[2]^=0xff;
    assert(!draw_window_ui(altered,nullptr)); // same shape/size, different art
    g_window_payload_pool.clear(); // force the allocation-failure path
    auto extended=next;append(extended);
    assert(!draw_window_ui(extended,nullptr)); // shared with frame 21, cannot mutate the suffix
    assert(bytes_written==written); // both bind failures were refused before upload
    g_window_pictures.seal(22);auto repeated=g_window_pictures.shown(ui::display());
    for(unsigned i=0;i<2;++i) {
        assert(repeated[i] && repeated[i]!=layers[i] && repeated[i]->gpu==layers[i]->gpu);
        assert(repeated[i]->packet.frame==22 && layers[i]->packet.frame==21);
        assert(repeated[i]->packet.owner_epoch==20 && layers[i]->packet.owner_epoch==19);
    }
    assert(creates==allocations+6);
    fail_group=false;
    auto future=next;future.frame=25;assert(draw_window_ui(future,nullptr));
    auto earlier=altered;earlier.frame=24;earlier.layer=ui::Layer::hud;
    const auto future_creates=creates,future_writes=writes;
    assert(!draw_window_ui(earlier,nullptr)); // cannot replace a newer pending HUD
    assert(creates==future_creates && writes==future_writes);
    earlier.layer=ui::Layer::modal;assert(draw_window_ui(earlier,nullptr)); // independent slot
    auto resized=ui::display();++resized.revision;ui::publish_display(resized);
    assert(!g_window_pictures.shown(resized)[0]);
    g_window_pictures.reset();assert(!g_window_pictures.shown(resized)[1]);

    // Test the production pool with a deliberately nonconsecutive fence.
    // CPU ownership alone is insufficient while an encoder is pending or
    // the actual GPU submission remains incomplete.
    {
        WindowLayer::Pool pool;
        auto payload=std::make_shared<WindowLayer::Payload>();
        payload->draw_capacity=256;payload->atlas_capacity=1024;
        const auto *identity=payload.get();
        pool.remember(payload,0);
        pool.record(identity);
        payload.reset();
        assert(!pool.acquire(128,512,100)); // still recorded, not submitted
        pool.submitted(137);
        assert(!pool.acquire(128,512,136)); // actual fence, not guessed last+1
        auto reusable=pool.acquire(128,512,137);
        assert(reusable && reusable.get()==identity);
        assert(!pool.acquire(128,512,137)); // immutable while leased
        reusable.reset();
        assert(pool.acquire(128,512,137).get()==identity);
        assert(!pool.acquire(257,512,137)); // capacities remain exact
        pool.clear();
        assert(!pool.acquire(128,512,137));
    }
    g_window_payload_pool.clear();
    const auto warm_creates=creates;
    // Two seconds of authored 60-Hz field HUD. Every exact-frame payload
    // survives; presentation repeats must not consume another source frame.
    for(std::uint64_t i=0;i<120;++i) {
        auto field=canvas(1000+i);field.authored_hud_base=true;
        append(field);field.images[0].pixels[0]=0xffabcdefu+std::uint32_t(i);
        ui::Packet wanted;assert(ui::encode(field,wanted));
        assert(draw_window_ui(field,nullptr));
        seal_source(field.frame);
        const auto current=g_window_pictures.shown(resized)[0];
        assert(current && current->packet.frame==field.frame &&
               current->packet.owner_epoch==field.owner_epoch);
        check_payload(*current,wanted);
        seal_source(field.frame); // retained source, not a new tick
        assert(g_window_pictures.shown(resized)[0]==current);
    }
    assert(creates<=warm_creates+6); // two alternating immutable payloads
    seal_source(1120); // no fresh HUD: must not leak onto later menu
    assert(!g_window_pictures.shown(resized)[0]);
    std::cout<<"120 authored 60-Hz HUD frames with retained presentation repeats PASS\n";
    std::cout<<"HUD uploads PASS: exact bytes, immutable shown frames, failure, limit, resize and reset\n";
}
