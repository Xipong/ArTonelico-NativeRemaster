#include "at1_hd_textures.hpp"
#include "at1_native_ui.hpp"
#include <at1/hal.h>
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
[[gnu::noinline]] void *operator new(std::size_t size) {
    if (fail_after==0) { fail_after=-1; allocation_failed=true; throw std::bad_alloc(); }
    if (fail_after>0) --fail_after;
    if (auto p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc();
}
[[gnu::noinline]] void *operator new[](std::size_t n) { return ::operator new(n); }
[[gnu::noinline]] void operator delete(void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void *p,std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p,std::size_t) noexcept { std::free(p); }

namespace {
#include "resident_texture_production.hpp"
constexpr std::uint64_t payload_bytes=8192,buffer_bytes=128*1024;
using Image=at1::hd::Image;
At1HalDevice device{};
At1HalQueue queue{};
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
At1HalBuffer buffer(std::uint64_t size,At1HalBufferUsage usage) {
    auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT; desc.size=size; desc.usage=usage;
    auto result=at1HalDeviceCreateBuffer(device,&desc); assert(result); return result;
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
    at1HalQueueWriteBuffer(queue,g_data,0,poison.data(),size);
    std::uint64_t uploaded{};
    upload_arena(g_arena,g_texture_resident.transfers,[&](auto offset,auto *bytes,auto count) {
        uploaded+=count; at1HalQueueWriteBuffer(queue,g_data,offset,bytes,count);
    });
    const auto read=buffer(size,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    const auto encoder=at1HalBeginEncoding(device,nullptr); assert(encoder);
    encode_resident_textures(encoder);
    // The first consumer follows all warm and alias copies in this encoder.
    at1HalEncoderCopyBufferToBuffer(encoder,g_data,0,read,0,size);
    const auto commands=at1HalEncoderFinish(encoder,nullptr); assert(commands);
    at1HalSubmit(queue,1,&commands);
    std::atomic_int mapped{};
    auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.userdata1=&mapped;
    callback.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void *p) {
        *static_cast<std::atomic_int *>(p)=status==At1HalMapAsyncStatus_Success?1:-1;
    };
    at1HalBufferMapAsync(read,At1HalMapMode_Read,0,size,callback);
    while (!mapped.load()) at1HalDevicePoll(device,true,nullptr);
    assert(mapped.load()==1);
    const auto *actual=at1HalBufferGetConstMappedRange(read,0,size); assert(actual);
    assert(std::memcmp(actual,g_arena.data(),size)==0);
    at1HalBufferUnmap(read); at1HalBufferRelease(read);
    at1HalCommandBufferRelease(commands); at1HalEncoderRelease(encoder);
    ++captures; return uploaded;
}
void exercise() {
    g_data=buffer(buffer_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    g_texture_resident.buffer=buffer(buffer_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    auto a=image("original"),b=alias(a,"alias-b"),c=alias(a,"alias-c");
    reset(); admit(a); admit(b); admit(c); admit(a);
    capture();
    std::cout<<"Cold aliases: every consumer receives its exact payload and descriptor\n";
    g_texture_resident.finish_submit(); g_arena.clear();
    admit(c,3,8); capture();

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
    g_texture_resident.finish_submit();g_arena.clear();
    ink_draw(17,8);
    const auto warm_text=capture();
    std::cout<<"Immutable text upload: cold="<<cold_text<<" warm="<<warm_text<<" coverage="<<payload_bytes<<" bytes\n";

    // Different generation and different immutable bytes must warm separately.
    reset(); admit(a); admit(b,4); auto different=image("other",1337); admit(different);
    capture();
    // Equal bytes at a different key are not pointer aliases. An exact same-key
    // receipt can still reuse them without conflating descriptor geometry.
    reset(); admit(a);
    auto equal=image("other-equal"); admit(equal);
    auto same=image("original"); admit(same);
    capture();

    // A canonical key replacement invalidates its old pointer hint.
    reset(); admit(a);
    auto changed=image("original",29); admit(changed); admit(c);
    capture();
    // A future or cleared same-submit warm receipt cannot initialize an alias.
    for (const auto next_serial:{6u,7u}) {
        reset(); admit(a); g_texture_resident.transfers.clear();
        admit(b,3,next_serial);
        capture();
    }
    // Complete CPU bytes survive a malformed late overlap, including bytes
    // belonging to an already-admitted alias. No sparse omission survives it.
    reset(); admit(a); admit(b);
    const auto overlapping=std::uint32_t(payload_bytes/4+4+512);
    const auto end=overlapping+different->blocks.size();
    if (end>g_arena.size()) g_arena.grow(end-g_arena.size());
    std::memcpy(g_arena.data()+overlapping,different->blocks.data(),payload_bytes);
    g_texture_resident.admit(overlapping,different,3,7);
    capture();
    reset(); const auto at=append(a); g_texture_resident.admit(at,a,3,7);
    g_texture_resident.admit(at,a,3,7);
    capture();

    unsigned failures{};
    for (const bool shared:{false,true}) for (int nth=0;nth<128;++nth) {
        reset();
        // Refuse each successive cold admission allocation. Whether admission
        // succeeds or falls back, the first consumer must still see all bytes.
        if (shared) admit(a);
        const auto value=shared?b:a; const auto offset=append(value);
        allocation_failed=false; fail_after=nth;
        g_texture_resident.admit(offset,value,3,7);
        fail_after=-1;
        capture();
        if (!allocation_failed) break;
        ++failures;
    }
    assert(failures>0);
    // Repeated immutable aliases remain correct across long-lived churn and
    // submission retirement, irrespective of cache size or eviction policy.
    reset();
    for (unsigned first=0;first<5003;first+=7) {
        for (unsigned i=first;i<std::min(first+7,5003u);++i) {
            auto many=alias(a,"churn-alias-"+std::to_string(i));
            admit(many,3,first+1);
        }
        capture();
        g_texture_resident.finish_submit();g_arena.clear();
    }
    admit(changed,4,5005);admit(c,4,5005);capture();
    std::cout<<"Resident alias readback: "<<captures<<" exact arenas; "<<failures
             <<" allocation failures; generation, stale key, overlap, receipt and alias churn passed\n";
    at1HalBufferRelease(g_texture_resident.buffer); g_texture_resident.buffer=nullptr;
    at1HalBufferRelease(g_data); g_data=nullptr;
}
}
int main() {
    const auto instance=at1HalCreateContext(nullptr); assert(instance);
    At1HalAdapter adapter{};
    auto options=AT1_HAL_ADAPTER_OPTIONS_INIT; options.backendType=At1HalBackendType_Vulkan;
    adapter = at1HalSelectAdapter(instance,&options);
    assert(adapter);
    std::atomic_uint errors{};
    auto desc=AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice *,At1HalErrorType,At1HalStringView message,void *p) {
        ++*static_cast<std::atomic_uint *>(p); std::cerr.write(message.data,message.length)<<'\n';
    };
    device = at1HalOpenDevice(adapter,&desc);
    assert(device);
    queue=at1HalDeviceGetQueue(device); assert(queue);
    exercise(); at1HalDevicePoll(device,true,nullptr); assert(!errors.load());
    at1HalQueueRelease(queue); at1HalDeviceRelease(device); at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
}
