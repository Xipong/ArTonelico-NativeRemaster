#include "../../vulkan_offscreen.hpp"
#include "render/gpu/present_capture.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>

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
    const ps2::native_video::BlitParams blit{640,448,2,1,0};
    vulkan_test::Gpu gpu("vulkan-cpu");
    const auto device = gpu.device.get();
    const At1VkExtent3D extent{2,1,1};
    const auto image = gpu.texture(extent,At1VkTextureFormat_BGRA8Unorm,
                                   At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst);
    const std::array<std::uint8_t,8> pixels{30,20,10,255,60,50,40,255};
    const At1VkTexelCopyBufferLayout layout{0,8,1};
    auto destination = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = image.get();
    at1VkUploadTexture(device,&destination,pixels.data(),pixels.size(),&layout,&extent);
    vulkan_test::Owned<At1VkEncoder,at1VkEncoderRelease> encoder(at1VkBeginEncoding(device));
    capture.encode(device,encoder.get(),image.get(),42,blit,1024);
    assert(capture.pending());
    capture.encode(device,encoder.get(),image.get(),43,blit,1024);
    assert(capture.pending()); // cannot overwrite a queued owner
    capture.complete(device,0,false);
    encoder.reset(at1VkBeginEncoding(device));
    assert(!capture.pending()&&capture.requested(42)&&!fs::exists(output/"present_00042.ppm"));
    capture.encode(device,encoder.get(),image.get(),42,blit,1024);
    const auto queued=gpu.submit(encoder.get());
    capture.discard(42,"window hidden before WSI returned");
    assert(capture.pending() && !capture.requested(42));
    assert(capture.complete(device,queued,true));
    encoder.reset(at1VkBeginEncoding(device));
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
    capture.encode(device,encoder.get(),image.get(),42,blit,1024);
    capture.complete(device,gpu.submit(encoder.get()),true);
    encoder.reset(at1VkBeginEncoding(device));
    std::ifstream unchanged(output/"present_00042.ppm",std::ios::binary);
    assert((std::string{std::istreambuf_iterator<char>(unchanged),{}})==bytes);
    assert(!capture.requested(42)); // existing evidence is never overwritten/retried forever
    capture.encode(device,encoder.get(),image.get(),43,blit,1);
    assert(!capture.pending()&&!capture.requested(43));
    capture.discard_all("source reset");
    assert(!capture.armed());
    capture.configure(At1VkTextureUsage_CopySrc,At1VkTextureFormat_BGRA8Unorm);
    capture.observe_source(41);
    capture.discard(41,"GS reset");
    capture.observe_source(42);
    assert(capture.requested(42)&&capture.requested(45));
    capture.observe_source(40);
    assert(!capture.armed()); // another timeline cannot satisfy the old request
    std::cout<<"PASS requested capture lifecycle, retry, exclusive RGB evidence and cancellation\n";
}
