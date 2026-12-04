// Exercise the real capture owner with controlled texture/readback boundaries.
// No GPU, window, game or user profile is opened.
#include "render/gpu/present_capture.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

namespace fake {
struct Texture {
    std::uint32_t width=2, height=1;
    At1VkTextureFormat format=At1VkTextureFormat_BGRA8Unorm;
    At1VkTextureUsage usage=At1VkTextureUsage_CopySrc;
    std::array<std::uint8_t,8> pixels{30,20,10,255,60,50,40,255};
} texture;
struct Buffer { std::vector<std::uint8_t> bytes; bool invalidated=false; };
unsigned buffers{}, reads{}, devices{};
constexpr At1VkSubmissionIndex submission=71;
At1VkSubmissionIndex waited{};
}

extern "C" {
std::uint32_t at1VkTextureGetWidth(At1VkTexture) { return fake::texture.width; }
std::uint32_t at1VkTextureGetHeight(At1VkTexture) { return fake::texture.height; }
At1VkTextureFormat at1VkTextureGetFormat(At1VkTexture) { return fake::texture.format; }
At1VkTextureUsage at1VkTextureGetUsage(At1VkTexture) { return fake::texture.usage; }
std::uint32_t at1VkTextureGetSampleCount(At1VkTexture) { return 1; }
void at1VkDeviceAddRef(At1VkDevice) { ++fake::devices; }
void at1VkDeviceRelease(At1VkDevice) { --fake::devices; }
At1VkBuffer at1VkDeviceCreateBuffer(At1VkDevice, const At1VkBufferDescriptor *descriptor) {
    assert(descriptor->memory==At1VkMemory_Readback);
    auto *buffer=new fake::Buffer;
    buffer->bytes.resize(descriptor->size);
    ++fake::buffers;
    return reinterpret_cast<At1VkBuffer>(buffer);
}
void at1VkEncoderCopyTextureToBuffer(At1VkEncoder, const At1VkTexelCopyTextureInfo *source,
                                          const At1VkTexelCopyBufferInfo *destination, const At1VkExtent3D *) {
    auto *buffer=reinterpret_cast<fake::Buffer*>(destination->buffer);
    const auto &pixels=reinterpret_cast<const fake::Texture *>(source->texture)->pixels;
    std::copy(pixels.begin(),pixels.end(),buffer->bytes.begin());
}
At1VkBool at1VkDevicePoll(At1VkDevice,At1VkBool wait,const At1VkSubmissionIndex *submission) {
    assert(wait && submission && *submission==fake::submission);
    fake::waited=*submission;return true;
}
At1VkBool at1VkBufferInvalidate(At1VkBuffer buffer,std::uint64_t offset,std::uint64_t size) {
    auto *value=reinterpret_cast<fake::Buffer*>(buffer);
    assert(fake::waited==fake::submission && !offset && size==value->bytes.size());
    ++fake::reads;value->invalidated=true;return true;
}
void *at1VkBufferHostPointer(At1VkBuffer buffer) {
    auto *value=reinterpret_cast<fake::Buffer*>(buffer);
    assert(value->invalidated);return value->bytes.data();
}
void at1VkBufferRelease(At1VkBuffer buffer) {
    assert(buffer && fake::buffers);delete reinterpret_cast<fake::Buffer*>(buffer);--fake::buffers;
}
}

int main(int argc,char **argv) {
    assert(argc==2);
    namespace pc=ps2::renderer::gpu::present_capture;
    namespace fs=std::filesystem;
    const fs::path output=argv[1];
    assert(ps2::os::set_env("PS2_PRESENT_CAPTURE_DIR",output.string()));
    assert(ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES","41,42,43,45"));
    pc::Capture capture;
    capture.configure(At1VkTextureUsage_None,At1VkTextureFormat_BGRA8Unorm);
    assert(!capture.armed()&&!capture.requested(42));
    capture.configure(At1VkTextureUsage_CopySrc,At1VkTextureFormat_BGRA8Unorm);
    assert(capture.armed()&&capture.requested(42)&&!capture.requested(44));
    capture.discard_before(42);
    assert(!capture.requested(41)&&capture.requested(42)&&capture.requested(43));
    const std::uint32_t blit[8]{640,448,0,0,0,2,1,0};
    auto texture=reinterpret_cast<At1VkTexture>(&fake::texture);
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    assert(capture.pending());
    capture.encode(nullptr,nullptr,texture,43,blit,1024);
    assert(capture.pending()); // cannot overwrite a queued owner
    capture.complete(nullptr,0,false);
    assert(!capture.pending()&&capture.requested(42)&&!fs::exists(output/"present_00042.ppm"));
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    capture.complete(nullptr,fake::submission,true);
    assert(!capture.pending()&&!capture.requested(42)&&capture.requested(43));
    std::ifstream file(output/"present_00042.ppm",std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file),{}};
    assert(bytes.find("source_frame=42 source=640x448 viewport=0,0,2,1")!=std::string::npos);
    const std::string expected{"\x0a\x14\x1e\x28\x32\x3c",6};
    assert(bytes.ends_with(expected)); // real BGRA->RGB conversion, row padding omitted
    capture.discard_before(44);
    assert(!capture.requested(43)&&capture.requested(45));
    capture.discard(45,"window hidden");
    capture.discard(45,"duplicate retirement");
    assert(!capture.armed());
    capture.configure(At1VkTextureUsage_CopySrc,At1VkTextureFormat_BGRA8Unorm);
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    capture.complete(nullptr,fake::submission,true);
    std::ifstream unchanged(output/"present_00042.ppm",std::ios::binary);
    assert((std::string{std::istreambuf_iterator<char>(unchanged),{}})==bytes);
    assert(!capture.requested(42)); // existing evidence is never overwritten/retried forever
    capture.encode(nullptr,nullptr,texture,43,blit,1);
    assert(!capture.pending()&&!capture.requested(43));
    capture.discard_all("source reset");
    assert(!capture.armed()&&!fake::buffers);
    capture.configure(At1VkTextureUsage_CopySrc,At1VkTextureFormat_BGRA8Unorm);
    capture.observe_source(41);
    capture.discard(41,"GS reset");
    capture.observe_source(42);
    assert(capture.requested(42)&&capture.requested(45));
    capture.observe_source(40);
    assert(!capture.armed()); // another timeline cannot satisfy the old request
    std::cout<<"PASS requested capture lifecycle, retry, exclusive RGB evidence and cancellation\n";
}
