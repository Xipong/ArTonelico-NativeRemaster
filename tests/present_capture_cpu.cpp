// Exercise the real capture owner with controlled texture/readback boundaries.
// No GPU, window, game or user profile is opened.
#include "gs/gpu/present_capture.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

namespace fake {
struct Texture {
    std::uint32_t width=2, height=1;
    WGPUTextureFormat format=WGPUTextureFormat_BGRA8Unorm;
    WGPUTextureUsage usage=WGPUTextureUsage_CopySrc;
    std::array<std::uint8_t,8> pixels{30,20,10,255,60,50,40,255};
} texture;
struct Buffer { std::vector<std::uint8_t> bytes; bool mapped=false; };
unsigned copies{}, releases{};
}

extern "C" {
std::uint32_t wgpuTextureGetWidth(WGPUTexture) { return fake::texture.width; }
std::uint32_t wgpuTextureGetHeight(WGPUTexture) { return fake::texture.height; }
WGPUTextureFormat wgpuTextureGetFormat(WGPUTexture) { return fake::texture.format; }
WGPUTextureUsage wgpuTextureGetUsage(WGPUTexture) { return fake::texture.usage; }
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *descriptor) {
    auto *buffer=new fake::Buffer;
    buffer->bytes.resize(descriptor->size);
    return reinterpret_cast<WGPUBuffer>(buffer);
}
void wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder, const WGPUTexelCopyTextureInfo *,
                                          const WGPUTexelCopyBufferInfo *destination, const WGPUExtent3D *) {
    auto *buffer=reinterpret_cast<fake::Buffer*>(destination->buffer);
    std::copy(fake::texture.pixels.begin(),fake::texture.pixels.end(),buffer->bytes.begin());
    ++fake::copies;
}
WGPUFuture wgpuBufferMapAsync(WGPUBuffer buffer,WGPUMapMode,std::size_t,std::size_t,WGPUBufferMapCallbackInfo callback) {
    reinterpret_cast<fake::Buffer*>(buffer)->mapped=true;
    callback.callback(WGPUMapAsyncStatus_Success,{},callback.userdata1,callback.userdata2);
    return {1};
}
WGPUBool wgpuDevicePoll(WGPUDevice,WGPUBool,const WGPUSubmissionIndex *) { return true; }
const void *wgpuBufferGetConstMappedRange(WGPUBuffer buffer,std::size_t,std::size_t) {
    const auto *value=reinterpret_cast<fake::Buffer*>(buffer);
    assert(value->mapped);return value->bytes.data();
}
void wgpuBufferUnmap(WGPUBuffer buffer) { reinterpret_cast<fake::Buffer*>(buffer)->mapped=false; }
void wgpuBufferRelease(WGPUBuffer buffer) {
    assert(buffer);delete reinterpret_cast<fake::Buffer*>(buffer);++fake::releases;
}
}

int main(int argc,char **argv) {
    assert(argc==2);
    namespace pc=ps2::gs::gpu::present_capture;
    namespace fs=std::filesystem;
    const fs::path output=argv[1];
    assert(ps2::os::set_env("PS2_PRESENT_CAPTURE_DIR",output.string()));
    assert(ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES","41,42,43,45"));
    pc::Capture capture;
    capture.configure(WGPUTextureUsage_None,WGPUTextureFormat_BGRA8Unorm);
    assert(!capture.armed()&&!capture.requested(42));
    capture.configure(WGPUTextureUsage_CopySrc,WGPUTextureFormat_BGRA8Unorm);
    assert(capture.armed()&&capture.requested(42)&&!capture.requested(44));
    capture.discard_before(42);
    assert(!capture.requested(41)&&capture.requested(42)&&capture.requested(43));
    const std::uint32_t blit[8]{640,448,0,0,0,2,1,0};
    auto texture=reinterpret_cast<WGPUTexture>(&fake::texture);
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    assert(capture.pending()&&fake::copies==1);
    capture.encode(nullptr,nullptr,texture,43,blit,1024);
    assert(capture.pending()&&fake::copies==1); // cannot overwrite a queued owner
    capture.complete(nullptr,false);
    assert(!capture.pending()&&capture.requested(42)&&!fs::exists(output/"present_00042.ppm"));
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    capture.complete(nullptr,true);
    assert(!capture.pending()&&!capture.requested(42)&&capture.requested(43));
    std::ifstream file(output/"present_00042.ppm",std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file),{}};
    assert(bytes.find("source_frame=42 gs=640x448 viewport=0,0,2,1")!=std::string::npos);
    const std::string expected{"\x0a\x14\x1e\x28\x32\x3c",6};
    assert(bytes.ends_with(expected)); // real BGRA->RGB conversion, row padding omitted
    capture.discard_before(44);
    assert(!capture.requested(43)&&capture.requested(45));
    capture.discard(45,"window hidden");
    capture.discard(45,"duplicate retirement");
    assert(!capture.armed());
    capture.configure(WGPUTextureUsage_CopySrc,WGPUTextureFormat_BGRA8Unorm);
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    capture.complete(nullptr,true);
    std::ifstream unchanged(output/"present_00042.ppm",std::ios::binary);
    assert((std::string{std::istreambuf_iterator<char>(unchanged),{}})==bytes);
    assert(!capture.requested(42)); // existing evidence is never overwritten/retried forever
    capture.encode(nullptr,nullptr,texture,43,blit,1);
    assert(!capture.pending()&&!capture.requested(43));
    capture.discard_all("source reset");
    assert(!capture.armed()&&fake::copies==3&&fake::releases==3);
    capture.configure(WGPUTextureUsage_CopySrc,WGPUTextureFormat_BGRA8Unorm);
    capture.observe_source(41);
    capture.discard(41,"GS reset");
    capture.observe_source(42);
    assert(capture.requested(42)&&capture.requested(45));
    capture.observe_source(40);
    assert(!capture.armed()); // another timeline cannot satisfy the old request
    std::cout<<"PASS requested capture lifecycle, retry, exclusive RGB evidence and cancellation\n";
}
