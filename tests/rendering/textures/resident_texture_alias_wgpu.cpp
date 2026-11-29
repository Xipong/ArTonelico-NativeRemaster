#include "at1_hd_textures.hpp"
#include "at1_native_ui.hpp"
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>

namespace {
thread_local int fail_after=-1;
thread_local bool allocation_failed{};
}
void *operator new(std::size_t size) {
    if (fail_after==0) { fail_after=-1; allocation_failed=true; throw std::bad_alloc(); }
    if (fail_after>0) --fail_after;
    if (auto p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p,std::size_t) noexcept { std::free(p); }
void operator delete[](void *p,std::size_t) noexcept { std::free(p); }

namespace {
#include "resident_texture_production.hpp"
constexpr std::uint64_t payload_bytes=8192,buffer_bytes=128*1024;
using Image=at1::hd::Image;
WGPUDevice device{};
WGPUQueue queue{};
unsigned captures{};

auto image(const std::string &key,unsigned seed=19) {
    auto value=std::make_shared<Image>();
    value->key=key; value->width=128; value->height=64; value->format=3;
    std::vector<std::uint32_t> words(payload_bytes/4);
    for (auto &word:words) { seed=seed*1664525u+1013904223u; word=seed; }
    value->blocks=std::move(words); return value;
}
auto alias(const std::shared_ptr<Image> &source,const std::string &key) {
    auto value=std::make_shared<Image>(*source);
    value->key=key; value->width=64; value->height=128;
    return value;
}
WGPUBuffer buffer(std::uint64_t size,WGPUBufferUsage usage) {
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT; desc.size=size; desc.usage=usage;
    auto result=wgpuDeviceCreateBuffer(device,&desc); assert(result); return result;
}
void reset() {
    g_arena.clear(); g_texture_resident.transfers.clear(); g_texture_resident.clear_entries();
    g_texture_resident.capacity=buffer_bytes;
}
std::uint32_t append(const std::shared_ptr<Image> &value) {
    const auto at=std::uint32_t(g_arena.size());
    std::memcpy(g_arena.grow(value->blocks.size()),value->blocks.data(),value->blocks.size()*4);
    const std::uint32_t descriptor[]{at,value->width,value->height,0x87654321};
    std::memcpy(g_arena.grow(4),descriptor,sizeof descriptor);
    return at;
}
void admit(const std::shared_ptr<Image> &value,std::uint64_t generation=3,std::uint64_t serial=7) {
    g_texture_resident.admit(append(value),value,generation,serial);
}
std::uint64_t capture() {
    const auto size=g_arena.size()*4;
    assert(size && size<=buffer_bytes);
    std::vector<std::uint32_t> poison(g_arena.size(),0xdeadc0de);
    wgpuQueueWriteBuffer(queue,g_data,0,poison.data(),size);
    std::uint64_t uploaded{};
    upload_arena(g_arena,g_texture_resident.transfers,[&](auto offset,auto *bytes,auto count) {
        uploaded+=count; wgpuQueueWriteBuffer(queue,g_data,offset,bytes,count);
    });
    const auto read=buffer(size,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    const auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
    const auto skipped=encode_resident_textures(encoder);
    assert(uploaded+skipped==size);
    // The first consumer follows all warm and alias copies in this encoder.
    wgpuCommandEncoderCopyBufferToBuffer(encoder,g_data,0,read,0,size);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
    wgpuQueueSubmit(queue,1,&commands);
    std::atomic_int mapped{};
    auto callback=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode=WGPUCallbackMode_AllowSpontaneous; callback.userdata1=&mapped;
    callback.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void *) {
        *static_cast<std::atomic_int *>(p)=status==WGPUMapAsyncStatus_Success?1:-1;
    };
    wgpuBufferMapAsync(read,WGPUMapMode_Read,0,size,callback);
    while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
    assert(mapped.load()==1);
    const auto *actual=wgpuBufferGetConstMappedRange(read,0,size); assert(actual);
    assert(std::memcmp(actual,g_arena.data(),size)==0);
    wgpuBufferUnmap(read); wgpuBufferRelease(read);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    ++captures; return uploaded;
}
void exercise() {
    g_data=buffer(buffer_bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    g_texture_resident.buffer=buffer(buffer_bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    auto a=image("original"),b=alias(a,"alias-b"),c=alias(a,"alias-c");
    reset(); admit(a); admit(b); admit(c); admit(a);
    assert(g_texture_resident.used==payload_bytes && g_texture_resident.transfers.size()==4);
    assert(g_texture_resident.transfers[0].warming);
    assert(capture()==payload_bytes+4*16);
    std::cout<<"Cold aliases: 4 exact payloads, 1 host upload, "<<3*payload_bytes<<" host bytes skipped\n";
    g_texture_resident.finish_submit(); g_arena.clear();
    admit(c,3,8); assert(capture()==16);

    // Text placement/tint/opacity descriptors change while the same immutable
    // coverage uses this existing residency owner and ordered copy stream.
    reset();
    auto prepared=std::make_shared<at1::native_ui::Ink>();
    prepared->width=8;prepared->height=16;
    prepared->samples.resize(payload_bytes/4);
    for(unsigned i=0;i<prepared->samples.size();++i)prepared->samples[i]=i%16;
    const std::shared_ptr<const at1::native_ui::Ink> ink=prepared;
    const auto ink_draw=[&](unsigned opacity,unsigned serial) {
        const auto at=std::uint32_t(g_arena.size());
        std::memcpy(g_arena.grow(ink->samples.size()),ink->samples.data(),payload_bytes);
        const std::uint32_t placement[]{at,opacity,0x1060f0u,17u+opacity};
        std::memcpy(g_arena.grow(4),placement,sizeof placement);
        g_texture_resident.admit_immutable(at,ink,ink->samples,serial);
    };
    ink_draw(128,7);ink_draw(64,7);
    const auto cold_text=capture();
    assert(g_texture_resident.used==payload_bytes && cold_text==payload_bytes+32);
    g_texture_resident.finish_submit();g_arena.clear();
    ink_draw(17,8);
    const auto warm_text=capture();
    assert(warm_text==16);
    std::cout<<"Immutable text upload: cold="<<cold_text<<" warm="<<warm_text<<" coverage="<<payload_bytes<<" bytes\n";

    // Different generation and different immutable bytes must warm separately.
    reset(); admit(a); admit(b,4); auto different=image("other",1337); admit(different);
    assert(g_texture_resident.used==3*payload_bytes && capture()==g_arena.size()*4);
    // Equal bytes at a different key are not pointer aliases. An exact same-key
    // receipt can still reuse them without conflating descriptor geometry.
    reset(); admit(a);
    auto equal=image("other-equal"); admit(equal);
    auto same=image("original"); admit(same);
    assert(g_texture_resident.used==2*payload_bytes && capture()==2*payload_bytes+3*16);

    // A canonical key replacement invalidates its old pointer hint.
    reset(); admit(a);
    auto changed=image("original",29); admit(changed); admit(c);
    assert(g_texture_resident.used==3*payload_bytes && capture()==g_arena.size()*4);
    // A future or cleared same-submit warm receipt cannot initialize an alias.
    for (const auto next_serial:{6u,7u}) {
        reset(); admit(a); g_texture_resident.transfers.clear();
        admit(b,3,next_serial);
        assert(g_texture_resident.transfers.empty() && capture()==g_arena.size()*4);
    }
    // Complete CPU bytes survive a malformed late overlap, including bytes
    // belonging to an already-admitted alias. No sparse omission survives it.
    reset(); admit(a); admit(b);
    const auto overlapping=std::uint32_t(payload_bytes/4+4+512);
    const auto end=overlapping+different->blocks.size();
    if (end>g_arena.size()) g_arena.grow(end-g_arena.size());
    std::memcpy(g_arena.data()+overlapping,different->blocks.data(),payload_bytes);
    g_texture_resident.admit(overlapping,different,3,7);
    assert(g_texture_resident.transfers.empty() && g_texture_resident.entries.empty());
    assert(capture()==g_arena.size()*4);
    reset(); const auto at=append(a); g_texture_resident.admit(at,a,3,7);
    g_texture_resident.admit(at,a,3,7);
    assert(g_texture_resident.transfers.empty() && capture()==g_arena.size()*4);

    unsigned failures{};
    for (const bool shared:{false,true}) for (int nth=0;nth<12;++nth) {
        reset();
        // Fresh vector/maps expose every cold allocation; aliases also force
        // growth after their entry has been published but before copy append.
        decltype(g_texture_resident.transfers){}.swap(g_texture_resident.transfers);
        decltype(g_texture_resident.entries){}.swap(g_texture_resident.entries);
        decltype(g_texture_resident.payload_keys){}.swap(g_texture_resident.payload_keys);
        if (shared) { admit(a); g_texture_resident.transfers.shrink_to_fit(); }
        const auto value=shared?b:a; const auto offset=append(value);
        allocation_failed=false; fail_after=nth;
        g_texture_resident.admit(offset,value,3,7);
        fail_after=-1;
        capture();
        if (!allocation_failed) break;
        ++failures;
    }
    assert(failures>=6);
    // Alias keys cannot grow forever while referring to one physical range.
    reset(); admit(a);
    for (unsigned i=1;i<=4096;++i) {
        auto many=alias(a,"bounded-alias-"+std::to_string(i));
        g_texture_resident.admit(i*4096,many,3,7);
    }
    assert(g_texture_resident.entries.size()==4096 && g_texture_resident.rollover);
    g_texture_resident.finish_submit(); assert(g_texture_resident.entries.empty());
    std::cout<<"Resident alias readback: "<<captures<<" exact arenas; "<<failures
             <<" allocation failures; generation, stale key, overlap, receipt and 4096-key bounds passed\n";
    wgpuBufferRelease(g_texture_resident.buffer); g_texture_resident.buffer=nullptr;
    wgpuBufferRelease(g_data); g_data=nullptr;
}
}
int main() {
    const auto instance=wgpuCreateInstance(nullptr); assert(instance);
    WGPUAdapter adapter{};
    auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT; options.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus status,WGPUAdapter a,WGPUStringView,void *p,void *) {
        assert(status==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter *>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&options,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    std::atomic_uint errors{};
    auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const WGPUDevice *,WGPUErrorType,WGPUStringView message,void *p,void *) {
        ++*static_cast<std::atomic_uint *>(p); std::cerr.write(message.data,message.length)<<'\n';
    };
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus status,WGPUDevice d,WGPUStringView,void *p,void *) {
        assert(status==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice *>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,&desc,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    queue=wgpuDeviceGetQueue(device); assert(queue);
    exercise(); wgpuDevicePoll(device,true,nullptr); assert(!errors.load());
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
}
