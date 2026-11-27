// Production GPU staging, with an in-memory WebGPU transport. No real GPU.
#include <webgpu/webgpu.h>
#include "at1_window_ui.hpp"
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>

namespace ui=at1::window_ui;
struct WGPUBufferImpl { std::vector<std::uint8_t> bytes; };
struct WGPUBindGroupImpl {};
namespace {
std::uint64_t bytes_written=0, creates=0, writes=0;
bool fail_group=false;
}
extern "C" WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *d) {
    ++creates;return new WGPUBufferImpl{std::vector<std::uint8_t>(d->size)};
}
extern "C" void wgpuBufferRelease(WGPUBuffer b) {delete b;}
extern "C" WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice,const WGPUBindGroupDescriptor *) {
    return fail_group?nullptr:new WGPUBindGroupImpl;
}
extern "C" void wgpuBindGroupRelease(WGPUBindGroup g) {delete g;}
extern "C" void wgpuQueueWriteBuffer(WGPUQueue,WGPUBuffer b,std::uint64_t off,const void *data,std::size_t bytes) {
    assert(bytes && !(bytes%4) && !(off%4) && off<=b->bytes.size() && bytes<=b->bytes.size()-off);
    std::memcpy(b->bytes.data()+off,data,bytes);bytes_written+=bytes;++writes;
}
#include "window_hud_upload_types.inc"
namespace {
ui::Pictures<WindowLayer> g_window_pictures;
enum class Mode { primary };
constexpr auto g_mode=Mode::primary;
const auto g_device=reinterpret_cast<WGPUDevice>(1);
const auto g_surface=reinterpret_cast<WGPUSurface>(1);
WGPUQueue g_queue=nullptr;
WGPUBindGroupLayout g_window_layout=nullptr;
std::atomic<bool> g_device_lost=false;
unsigned g_surface_width=1920,g_surface_height=1080;
struct {std::uint64_t maxBufferSize=1<<20,maxStorageBufferBindingSize=1<<20;} g_video_limits;
WGPURenderPipeline g_window_pipeline=nullptr;
}
#include "window_hud_upload_functions.inc"

struct DisplaySource {std::uint32_t fbp,fbw,psm;};
static void seal_source(std::uint64_t frame,const DisplaySource &src) {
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
        assert(!std::memcmp(layer.gpu->atlas->bytes.data(),expected.atlas.data(),atlas_bytes));
    };

    auto hud=canvas(20);
    append(hud);
    const char *failure=nullptr;
    assert(!draw_window_ui(hud,&failure) && !std::strcmp(failure,"window-pipeline-unavailable"));
    assert(!creates && !writes);
    g_window_pipeline=reinterpret_cast<WGPURenderPipeline>(1);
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
    // Independent source model: an authored native HUD replaces the HUD
    // content of its WRITE bank. Display chooses that bank's latest payload,
    // not necessarily this source's payload. Empty banks still show a menu.
    const DisplaySource banks[]={{0,10,0},{0x1180,10,1}};
    struct Reference {std::uint64_t frame{};ui::Packet packet;};
    std::array<Reference,2> reference{};
    constexpr std::array<std::array<unsigned,2>,12> handoffs{{
        {1,0},{0,1},{0,1},{0,1},{1,1},{0,1},
        {1,0},{1,0},{0,0},{1,0},{0,1},{1,1}}};
    unsigned random=0x17a0u;
    for(unsigned i=0;i<160;++i) {
        random=random*1664525u+1013904223u;
        const auto route=i<handoffs.size() ? handoffs[i] :
            std::array<unsigned,2>{(random>>9)&1u,(random>>20)&1u};
        const auto writer=route[0],scanout=route[1];
        auto field=canvas(1000+i);field.authored_hud_base=true;append(field);
        // Unique translucent content exposes a wrong bank/age as well as
        // missing output. Compare exact uploaded bytes, not a packet count.
        field.images[0].pixels.assign(64,0x80000000u|((i+1)*0x010307u&0x00ffffffu));
        ui::Packet wanted;assert(ui::encode(field,wanted));
        reference[writer]={field.frame,wanted};
        assert(draw_window_ui(field,nullptr));
        g_window_pictures.observe_authored_hud_bank(field.frame,field.owner_epoch,field.space.display,
                                                    {banks[writer].fbp,banks[writer].fbw,banks[writer].psm});
        seal_source(field.frame,banks[scanout]);
        const auto shown_field=g_window_pictures.shown(resized)[0];
        const auto &expected_bank=reference[scanout];
        assert(bool(shown_field)==bool(expected_bank.frame));
        if(shown_field) {
            assert(shown_field->packet.frame==expected_bank.frame);
            check_payload(*shown_field,expected_bank.packet);
        }
        seal_source(field.frame,banks[scanout]);
        assert(g_window_pictures.shown(resized)[0]==shown_field);
    }
    seal_source(1160,banks[0]); // no fresh field source: never retain on a menu
    assert(!g_window_pictures.shown(resized)[0]);
    std::cout<<"160 authored HUD sources match independent per-bank payloads, including held scanout and empty menu banks\n";
    std::cout<<"HUD uploads PASS: exact bytes, immutable shown frames, failure, limit, resize and reset\n";
}
