// Exercise the real capture owner with controlled texture/readback boundaries.
// No GPU, window, game or user profile is opened.
#include "render/gpu/present_capture.hpp"
#include "render/gpu/scene_motion_witness.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

namespace fake {
struct Texture {
    std::uint32_t width=2, height=1;
    At1HalTextureFormat format=At1HalTextureFormat_BGRA8Unorm;
    At1HalTextureUsage usage=At1HalTextureUsage_CopySrc;
    std::array<std::uint8_t,8> pixels{30,20,10,255,60,50,40,255};
} texture;
struct Buffer { std::vector<std::uint8_t> bytes; bool invalidated=false; };
unsigned buffers{}, reads{}, devices{};
constexpr At1HalSubmissionIndex submission=71;
At1HalSubmissionIndex waited{};
}

extern "C" {
std::uint32_t at1HalTextureGetWidth(At1HalTexture) { return fake::texture.width; }
std::uint32_t at1HalTextureGetHeight(At1HalTexture) { return fake::texture.height; }
At1HalTextureFormat at1HalTextureGetFormat(At1HalTexture) { return fake::texture.format; }
At1HalTextureUsage at1HalTextureGetUsage(At1HalTexture) { return fake::texture.usage; }
std::uint32_t at1HalTextureGetSampleCount(At1HalTexture) { return 1; }
void at1HalDeviceAddRef(At1HalDevice) { ++fake::devices; }
void at1HalDeviceRelease(At1HalDevice) { --fake::devices; }
At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice, const At1HalBufferDescriptor *descriptor) {
    assert(descriptor->memory==At1HalMemory_Readback);
    auto *buffer=new fake::Buffer;
    buffer->bytes.resize(descriptor->size);
    ++fake::buffers;
    return reinterpret_cast<At1HalBuffer>(buffer);
}
void at1HalEncoderCopyTextureToBuffer(At1HalEncoder, const At1HalTexelCopyTextureInfo *source,
                                          const At1HalTexelCopyBufferInfo *destination, const At1HalExtent3D *) {
    auto *buffer=reinterpret_cast<fake::Buffer*>(destination->buffer);
    const auto &pixels=reinterpret_cast<const fake::Texture *>(source->texture)->pixels;
    std::copy(pixels.begin(),pixels.end(),buffer->bytes.begin());
}
At1HalBool at1HalDevicePoll(At1HalDevice,At1HalBool wait,const At1HalSubmissionIndex *submission) {
    assert(wait && submission && *submission==fake::submission);
    fake::waited=*submission;return true;
}
At1HalBool at1HalBufferInvalidate(At1HalBuffer buffer,std::uint64_t offset,std::uint64_t size) {
    auto *value=reinterpret_cast<fake::Buffer*>(buffer);
    assert(fake::waited==fake::submission && !offset && size==value->bytes.size());
    ++fake::reads;value->invalidated=true;return true;
}
void *at1HalBufferHostPointer(At1HalBuffer buffer) {
    auto *value=reinterpret_cast<fake::Buffer*>(buffer);
    assert(value->invalidated);return value->bytes.data();
}
void at1HalBufferRelease(At1HalBuffer buffer) {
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
    capture.configure(At1HalTextureUsage_None,At1HalTextureFormat_BGRA8Unorm);
    assert(!capture.armed()&&!capture.requested(42));
    capture.configure(At1HalTextureUsage_CopySrc,At1HalTextureFormat_BGRA8Unorm);
    assert(capture.armed()&&capture.requested(42)&&!capture.requested(44));
    capture.discard_before(42);
    assert(!capture.requested(41)&&capture.requested(42)&&capture.requested(43));
    const std::uint32_t blit[8]{640,448,0,0,0,2,1,0};
    auto texture=reinterpret_cast<At1HalTexture>(&fake::texture);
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
    capture.configure(At1HalTextureUsage_CopySrc,At1HalTextureFormat_BGRA8Unorm);
    capture.encode(nullptr,nullptr,texture,42,blit,1024);
    capture.complete(nullptr,fake::submission,true);
    std::ifstream unchanged(output/"present_00042.ppm",std::ios::binary);
    assert((std::string{std::istreambuf_iterator<char>(unchanged),{}})==bytes);
    assert(!capture.requested(42)); // existing evidence is never overwritten/retried forever
    capture.encode(nullptr,nullptr,texture,43,blit,1);
    assert(!capture.pending()&&!capture.requested(43));
    capture.discard_all("source reset");
    assert(!capture.armed()&&!fake::buffers);
    capture.configure(At1HalTextureUsage_CopySrc,At1HalTextureFormat_BGRA8Unorm);
    capture.observe_source(41);
    capture.discard(41,"GS reset");
    capture.observe_source(42);
    assert(capture.requested(42)&&capture.requested(45));
    capture.observe_source(40);
    assert(!capture.armed()); // another timeline cannot satisfy the old request
    fs::current_path(output);
    using ps2::renderer::gpu::SceneMotionWitness;
    fake::Texture middle=fake::texture, right=fake::texture;
    middle.pixels[0]=31; right.pixels[0]=32;
    const std::array<At1HalTexture,3> source{texture,reinterpret_cast<At1HalTexture>(&middle),reinterpret_cast<At1HalTexture>(&right)};
    auto device=reinterpret_cast<At1HalDevice>(&fake::texture);
    auto encoder=reinterpret_cast<At1HalEncoder>(&fake::texture);
    const auto encode=[&](SceneMotionWitness &owner) {return owner.encode(device,encoder,source,1024,42,43,1,3,8,true);};
    const auto before_reads=fake::reads;
    SceneMotionWitness off(""), out_of_range("12,32"), prepared("41,44"), rejected("41,44"), result("41,44");
    assert(!encode(off)&&!encode(out_of_range)&&!fake::buffers);
    assert(encode(prepared)&&!encode(prepared));
    prepared.finish(device); // not an actual present: discard without reading
    assert(encode(rejected));
    rejected.presented(At1HalStatus_Error,fake::submission);
    rejected.finish(device);
    assert(fake::reads==before_reads&&!fs::exists("motion-witness.json")&&!fs::exists("motion-middle.ppm"));
    assert(encode(result));
    result.presented(At1HalStatus_Success,fake::submission);
    assert(fake::reads==before_reads&&!fs::exists("motion-witness.json")); // no wait or file I/O at present
    result.finish(device);
    assert(!fake::buffers&&!fake::devices);
    const auto contents=[](const fs::path &p) {
        std::ifstream in(p,std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in),{}};
    };
    assert(contents("motion-left.ppm").ends_with(expected));
    assert(contents("motion-middle.ppm").ends_with(std::string("\x0a\x14\x1f\x28\x32\x3c",6)));
    assert(contents("motion-right.ppm").ends_with(std::string("\x0a\x14\x20\x28\x32\x3c",6)));
    const auto receipt=contents("motion-witness.json");
    assert(receipt.find("\"left\":42,\"right\":43,\"slot\":1,\"numerator\":3,\"denominator\":8")!=std::string::npos);
    assert(receipt.find("\"window_hud\":\"frozen-left\"")!=std::string::npos);

    fs::create_directory("held");
    fs::current_path("held");
    SceneMotionWitness held("42,45");
    assert(held.requested(42,44) && !held.requested(42,45));
    assert(!held.encode(device,encoder,source,1024,42,44,0,7,8,true,true));
    assert(!held.encode(device,encoder,source,1024,42,44,11,8,8,true,true));
    assert(!held.encode(device,encoder,source,1024,42,43,5,7,8,true,true));
    assert(!held.encode(device,encoder,source,1024,42,44,11,7,8,false,true));
    assert(held.encode(device,encoder,source,1024,42,44,11,7,8,true,true));
    held.presented(At1HalStatus_Success,fake::submission);
    held.finish(device);
    const auto held_receipt=contents("motion-witness.json");
    assert(held_receipt.find("\"left\":42,\"right\":44,\"slot\":11")!=std::string::npos);
    assert(held_receipt.find("\"window_hud\":\"frozen-held\"")!=std::string::npos);
    std::cout<<"PASS requested capture lifecycle, retry, exclusive RGB evidence and cancellation\n";
}
