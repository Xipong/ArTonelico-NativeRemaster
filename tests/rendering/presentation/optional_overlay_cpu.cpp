#include "display/window_ui.hpp"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace gpu=ps2::renderer::gpu;
namespace detail=gpu::detail;

// Real overlay owner against deterministic backend refusal. Keeping the two
// published buffer handles permits checking stale visibility and retry without
// replacing the production allocator/descriptor transaction itself.
struct At1VkDeviceImpl {};
struct At1VkDescriptorSetLayoutImpl {};
struct At1VkBufferImpl { std::vector<std::uint8_t> bytes; };
struct At1VkDescriptorSetImpl { At1VkBuffer pixels,rect; };
namespace {
At1VkDeviceImpl device;
At1VkDescriptorSetLayoutImpl layout;
bool available=true, fail_allocate=false, fail_group=false, lost=false, unexpected=false;
At1VkBuffer fail_upload{};
unsigned buffers{}, groups{}, uploads{};
struct DeviceLost : std::exception {};
}

namespace ps2::renderer::gpu {
bool has_surface() { return available; }
namespace detail {
At1VkDevice g_device=&device;
At1VkLimits g_video_limits=AT1_VK_LIMITS_INIT;
Overlay g_overlay;
static SurfacePrograms programs(At1VkTextureFormat_RGBA8Unorm);
const SurfacePrograms *g_programs=&programs;
void require_live_device() { if (lost) throw DeviceLost{}; }
}
}

// This allocator-only fixture never creates or owns a render pipeline.
extern "C" void at1VkRenderPipelineRelease(At1VkRenderPipeline) { std::abort(); }
extern "C" void at1VkDescriptorSetLayoutRelease(At1VkDescriptorSetLayout handle) { assert(handle==&layout); }
extern "C" At1VkBuffer at1VkDeviceCreateBuffer(At1VkDevice, const At1VkBufferDescriptor *d) {
    if (fail_allocate) return nullptr;
    ++buffers;
    return new At1VkBufferImpl{std::vector<std::uint8_t>(d->size)};
}
extern "C" void at1VkBufferRelease(At1VkBuffer b) { assert(buffers); --buffers; delete b; }
extern "C" At1VkDescriptorSet at1VkDeviceCreateDescriptorSet(At1VkDevice, const At1VkDescriptorSetDescriptor *d) {
    if (fail_group) return nullptr;
    assert(d->entryCount==2 && d->layout==&layout);
    ++groups;
    return new At1VkDescriptorSetImpl{d->entries[0].buffer,d->entries[1].buffer};
}
extern "C" void at1VkDescriptorSetRelease(At1VkDescriptorSet d) { assert(groups); --groups; delete d; }
extern "C" At1VkBool at1VkUploadBuffer(At1VkDevice,At1VkBuffer b,std::uint64_t offset,const void *data,std::size_t size) {
    ++uploads;
    if (unexpected) throw std::logic_error("unexpected backend error");
    if (b==fail_upload) return false;
    assert(b && offset+size<=b->bytes.size());
    std::memcpy(b->bytes.data()+offset,data,size);
    return true;
}

int main() {
    auto &o=detail::g_overlay;
    detail::g_video_limits.maxBufferSize=detail::g_video_limits.maxStorageBufferBindingSize=2u<<20;
    o.layout=&layout;
    o.rect=detail::make_ui_buffer(16,At1VkBufferUsage_Uniform);
    const std::uint32_t white=0xffffffff, red=0xff0000ff;
    const auto show=[&] {
        gpu::set_overlay(&white,1,1,3,4);
        assert(o.on && o.width==1 && o.height==1 && o.x==3 && o.y==4 &&
               o.group && o.group->pixels==o.pixels && o.group->rect==o.rect);
    };
    show();
    const auto small=o.pixels;
    const auto group=o.group;
    const auto capacity=o.capacity;
    assert(buffers==2 && groups==1);

    for (auto buffer:{o.pixels,o.rect}) {
        fail_upload=buffer;
        // Missing optional pixels should not escape into SDL's ordinary
        // graphics transaction; old pixels must not flash at the new rect.
        try { gpu::set_overlay(&red,1,1,5,6); }
        catch (const std::runtime_error &e) { std::cerr<<"optional update threw: "<<e.what()<<'\n'; return 1; }
        assert(!o.on && o.pixels==small && o.group==group && o.capacity==capacity);
        fail_upload=nullptr;
        show();
    }

    auto large=std::vector<std::uint32_t>(1024*512,white);
    fail_allocate=true;
    gpu::set_overlay(large.data(),1024,512,0,0);
    assert(!o.on && o.pixels==small && o.group==group && o.capacity==capacity && buffers==2 && groups==1);
    fail_allocate=false;
    fail_group=true;
    gpu::set_overlay(large.data(),1024,512,0,0);
    assert(!o.on && o.pixels==small && o.group==group && o.capacity==capacity && buffers==2 && groups==1);
    fail_group=false;
    gpu::set_overlay(large.data(),1024,512,0,0);
    assert(o.on && o.width==1024 && o.height==512 && o.capacity==2u<<20 && buffers==2 && groups==1);
    // Resize without a new upload. A panel touching the outside edge must
    // not draw a one-pixel stripe or invalidate a reusable scene paint.
    gpu::set_overlay(large.data(),1024,512,100,50);
    const auto recorded=uploads;
    gpu::VisualSceneOutput::SampledImage image;
    image.paint_serial=1;
    const auto verify=[&](unsigned width,unsigned height,ps2::native_video::PixelRect expected) {
        const auto plan=detail::plan_window_ui({}, {0,0,int(width),int(height)}, {width,height});
        assert(plan.overlay==expected);
        const ps2::native_video::BlitParams params{width,height,width,height,0};
        const auto tag=detail::visual::blit_tag(image,params,plan);
        assert(bool(tag)==expected.empty() && uploads==recorded);
    };
    verify(100,300,{});
    verify(300,50,{});
    verify(80,40,{});
    verify(101,51,{100,50,1,1});
    verify(200,150,{100,50,100,100});
    verify(1280,720,{100,50,1024,512});
    assert(o.width==1024 && o.height==512 && o.on);
    auto count=uploads;
    gpu::set_overlay(&white,UINT32_MAX,UINT32_MAX,0,0);
    assert(!o.on && uploads==count);
    show();

    available=false;
    gpu::set_overlay(&white,1,1,0,0);
    assert(!o.on);
    available=true;
    show();
    gpu::set_overlay(nullptr,0,0,0,0);
    assert(!o.on);

    // Device-loss and unrelated exceptions keep their own error boundary.
    lost=true;
    fail_upload=o.pixels;
    bool caught=false;
    try { gpu::set_overlay(&white,1,1,0,0); } catch (const DeviceLost &) { caught=true; }
    assert(caught && !o.on);
    lost=false;
    fail_upload=nullptr;
    unexpected=true;
    caught=false;
    try { gpu::set_overlay(&white,1,1,0,0); } catch (const std::logic_error &) { caught=true; }
    assert(caught && !o.on);
    unexpected=false;
    show();
    o.reset();
    assert(!buffers && !groups);
    std::cout<<"Optional notice upload, allocation, extent, device-loss distinction and recovery verified\n";
}
