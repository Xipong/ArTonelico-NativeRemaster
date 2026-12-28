#include "at1/texture_resource_manager.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

namespace scene = at1::vulkan_scene;

// Only the device boundary is substituted: the real manager and its actual
// material/surface retirement code execute. Track the bytes held by texture
// references, including those independently retained by a submitted consumer.
struct At1VkDeviceImpl {};
struct At1VkDescriptorSetLayoutImpl {};
struct At1VkTextureImpl { std::uint64_t bytes; unsigned id, refs; };
struct At1VkDescriptorSetImpl { At1VkTexture texture; };
namespace {
constexpr std::uint64_t MiB = 1u << 20;
At1VkDeviceImpl device;
At1VkDescriptorSetLayoutImpl layout;
std::uint64_t live{}, peak{}, attempted{}, limit = scene::TextureResourceManager::surface_budget;
unsigned allocations{}, refusals{}, fail_on{};

void begin_window() { peak=attempted=live; }
unsigned id(const scene::TextureSurface *s) { assert(s && s->color); return s->color->id; }
}

extern "C" At1VkStatus at1VkDeviceGetLimits(At1VkDevice, At1VkLimits *limits) {
    limits->maxTextureDimension2D=4096;
    return At1VkStatus_Success;
}
extern "C" At1VkTexture at1VkDeviceCreateTexture(At1VkDevice, const At1VkTextureDescriptor *d) {
    assert(d->format==scene::MaterialPipeline::color_format || d->format==scene::MaterialPipeline::depth_format);
    assert(d->size.depthOrArrayLayers==1);
    const std::uint64_t bytes=4ull*d->size.width*d->size.height;
    attempted=std::max(attempted,live+bytes);
    if (live+bytes>limit || (fail_on && allocations+1==fail_on)) { ++refusals; return nullptr; }
    live+=bytes;
    peak=std::max(peak,live);
    return new At1VkTextureImpl{bytes,++allocations,1};
}
extern "C" At1VkTexture at1VkTextureAddRef(At1VkTexture t) { ++t->refs; return t; }
extern "C" void at1VkTextureRelease(At1VkTexture t) {
    assert(t && t->refs);
    if (!--t->refs) { live-=t->bytes; delete t; }
}
extern "C" void at1VkDescriptorSetRelease(At1VkDescriptorSet d) {
    at1VkTextureRelease(d->texture);
    delete d;
}

namespace at1::vulkan_scene {
bool MaterialPipeline::init(At1VkDevice, NearDepth, bool) { materials_=&layout; return true; }
MaterialPipeline::~MaterialPipeline() = default;
At1VkDescriptorSet MaterialPipeline::create_material(At1VkDevice,At1VkTexture t,bool,unsigned) const {
    return new At1VkDescriptorSetImpl{at1VkTextureAddRef(t)};
}
}

int main() {
    scene::MaterialPipeline materials;
    assert(materials.init(&device,scene::NearDepth::small));
    scene::TextureResourceManager manager(materials,&device);
    assert(manager.ready());
    using E=scene::TextureExtent;
    const std::array old{E{2048,2048},E{2048,2048}};
    const std::array before_snapshots{E{1024,1024},E{1024,1024}};
    assert(manager.prepare_surfaces(old,before_snapshots));
    assert(live==76*MiB);
    const auto original=id(manager.surface(0)), original_snapshot=id(manager.snapshot(1));
    const auto kept_snapshot=id(manager.snapshot(0));

    const std::array next{E{2304,2304},E{2304,2304}};
    const std::array next_snapshots{E{1024,1024},E{1280,1280}};
    assert(manager.accepts_surfaces(next,next_snapshots));
    const std::array invalid{E{4096,4096},E{4096,4096}};
    assert(!manager.prepare_surfaces(invalid,next_snapshots));
    assert(id(manager.surface(0))==original && id(manager.snapshot(1))==original_snapshot && live==76*MiB);
    begin_window();
    // The post-resize set fits in 95.25 MiB. A hard 96 MiB device boundary
    // rejects the prior implementation's allocation-before-retirement order.
    const auto resized=manager.prepare_surfaces(next,next_snapshots);
    std::cout << "resize accepted=" << resized << " peak=" << peak << " attempted=" << attempted << " refused=" << refusals << std::endl;
    assert(resized);
    assert(live==95*MiB+MiB/4 && peak==live && attempted==live && refusals==0);
    assert(id(manager.surface(0))!=original && id(manager.snapshot(1))!=original_snapshot);
    assert(id(manager.snapshot(0))==kept_snapshot);
    const auto kept_surface=id(manager.surface(0));
    const auto count=allocations;
    assert(manager.prepare_surfaces(next,next_snapshots));
    assert(allocations==count && id(manager.surface(0))==kept_surface);

    // A prior consumer retains its source independently; no released cache
    // handle makes that image invalid. This extra ref is external to the cap.
    const auto retained=at1VkTextureAddRef(manager.surface(1)->color);
    const auto retained_id=retained->id;
    const std::array shrink{E{2304,2304},E{1024,1024}};
    assert(manager.prepare_surfaces(shrink,next_snapshots));
    assert(retained->id==retained_id && retained->refs==1);
    assert(id(manager.surface(0))==kept_surface);
    at1VkTextureRelease(retained);
    assert(live==62*MiB+3*MiB/4);

    // Optional inactive targets remain warm only within the available budget.
    const std::array one{E{2304,2304}};
    const std::array zero{E{},E{}};
    assert(manager.prepare_surfaces(one,zero));
    assert(id(manager.surface(0))==kept_surface && manager.surface(1) && manager.snapshot(0));
    begin_window();
    // Force a depth allocation failure for the first changed pair. Its
    // temporary color + descriptor must be retired; a retry must be allowed.
    fail_on=allocations+2;
    assert(!manager.prepare_surfaces(next,next_snapshots));
    assert(id(manager.surface(0))==kept_surface && !manager.surface(1));
    assert(id(manager.snapshot(0))==kept_snapshot);
    fail_on=0;
    assert(manager.prepare_surfaces(next,next_snapshots));
    assert(live==95*MiB+MiB/4 && peak<=limit && attempted<=limit && refusals==1);
    manager.reset();
    assert(!live);
    std::cout<<"Compatible/inactive reuse, retain, refusal, retry and budget verified\n";
}
