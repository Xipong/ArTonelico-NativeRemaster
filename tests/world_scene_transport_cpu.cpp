#define PS2_GPU 1
#include "at1_scene_source.hpp"
#include "authored_scene.hpp"
#include "ps2/at1_tail_trace.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <variant>

namespace ps2 {
struct Cpu {};
namespace gif {
bool path3_ready = true;
bool authored_path3_boundary() { return path3_ready; }
bool native_ui_transfer_ready() { return path3_ready; }
}

namespace gs {
namespace {
namespace bus = queue;

enum class Operation { prepare, uv, material, draw, retire, present };
struct Observation {
    Operation operation;
    unsigned id;
    bool raster = false;
    bool operator==(const Observation &) const = default;
};
std::optional<Observation> observed;
unsigned material_id;
void record(Operation operation, unsigned id, bool raster = false) {
    assert(!observed);
    observed = Observation{operation, id, raster};
}
bool gpu_on() { return true; }
[[maybe_unused]] std::uint64_t frame_count() { return 1; }

namespace gpu {
void prepare_world_geometry(const scene_source::WorldMeshResource &source) {
    assert(source.geometry && source.geometry->revision == source.resource);
    record(Operation::prepare, source.resource);
}
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    assert(value->source && value->source->frame == value->frame);
    record(Operation::uv, value->frame);
}
void retire_world_geometry(std::uint32_t begin, unsigned bytes) {
    assert(bytes == 1);
    record(Operation::retire, begin);
}
} // namespace gpu

void draw_world(const scene_source::WorldDraw &source, bool raster) {
    assert(source.geometry && source.geometry->revision == source.instance);
    assert(source.material && source.material->revision == source.instance);
    assert(material_id == source.instance);
    record(Operation::draw, source.instance, raster);
}

[[maybe_unused]] void apply_world_material(const scene_source::WorldMaterial &) {}

void apply_world_tail(const scene_source::MaterialTail &tail) {
    assert(tail.mask == scene_source::material_fog);
    material_id = tail.fog;
    record(Operation::material, material_id);
}

/* WORLD_OWNER */

void relay_world() {
    bus::role() = bus::Role::Ingress;
    auto &in = bus::ingress();
    auto &out = bus::render();
    bus::Header h;
    const std::uint8_t *payload;
    while (in.peek(h, payload)) {
        switch (h.type) {
        /* INGRESS_WORLD */
        default:
            out.post(static_cast<bus::Type>(h.type), h.arg0, h.arg1, payload, h.bytes);
            break;
        }
        in.pop(h);
    }
    out.flush();
}

void consume(Operation operation, unsigned id, bool raster = false, bool stale = false) {
    bus::role() = bus::Role::Render;
    auto &render = bus::render();
    bus::Header h;
    const std::uint8_t *payload;
    while (!render.peek(h, payload)) render.wait_for_work(10);
    switch (h.type) {
    /* GS_WORLD */
    case bus::kPresent:
        record(Operation::present, h.arg0);
        break;
    default:
        assert(false);
    }
    if (stale) assert(!observed);
    else assert((observed == Observation{operation, id, raster}));
    observed.reset();
    render.pop(h);
}

struct Leases {
    std::weak_ptr<const scene_source::WorldGeometry> mesh;
    std::weak_ptr<const scene_source::WorldMaterial> material;
    std::weak_ptr<scene_source::WorldUvValue> uv;
};

Leases publish(unsigned id) {
    bus::role() = bus::Role::Emulation;
    auto mesh = std::make_shared<scene_source::WorldGeometry>();
    mesh->revision = id;
    mesh->count = 1;
    auto uv = std::make_shared<scene_source::WorldUvValue>();
    uv->frame = id;
    auto expression = std::make_shared<scene_source::WorldUvExpression>();
    expression->frame = id;
    uv->source = std::move(expression);
    auto material = std::make_shared<scene_source::WorldMaterial>();
    material->revision = id;

    scene_source::WorldDraw draw;
    draw.resource = draw.instance = draw.lifetime = id;
    draw.geometry = mesh;
    draw.material = material;
    draw.source.version = scene_source::qmap_version;
    draw.source.kind = scene_source::qmap_quad;
    draw.source.camera.identity = draw.source.camera.generation = draw.source.camera.sample = 1;

    Cpu cpu;
    assert(prepare_world_geometry({id, id, mesh}));
    assert(prepare_world_uv(cpu, 0, uv));
    assert(submit_world_material(cpu, 0, {.mask = scene_source::material_fog, .fog = id}));
    assert(submit_world_geometry(cpu, 0, draw));
    retire_world_geometry(id, 1);
    return {mesh, material, uv};
}

void expect_group(unsigned id, const Leases &leases, bool raster = true, bool stale = false) {
    assert(!leases.mesh.expired() && !leases.material.expired() && !leases.uv.expired());
    consume(Operation::prepare, id);
    assert(!leases.mesh.expired());
    consume(Operation::uv, id);
    assert(leases.uv.expired());
    consume(Operation::material, id);
    consume(Operation::draw, id, raster, stale);
    assert(leases.mesh.expired() && leases.material.expired());
    consume(Operation::retire, id);
}

void backlog(bool relay) {
    // Before the renderer can consume anything, queue 384 draws and 768
    // resource/UV preparations on the same ordered bus.
    constexpr unsigned count = 384;
    std::array<Leases, count> leases;
    for (unsigned i = 1; i <= count; ++i) {
        leases[i - 1] = publish(i);
        if (i == count / 2) bus::post(bus::kPresent, i, 0, nullptr, 0);
    }
    std::thread relay_owner;
    if (relay) {
        assert(bus::render().empty());
        relay_owner = std::thread(relay_world);
    }
    for (unsigned i = 1; i <= count; ++i) {
        expect_group(i, leases[i - 1]);
        if (i == count / 2) consume(Operation::present, i);
    }
    if (relay_owner.joinable()) {
        relay_owner.join();
        assert(bus::ingress().empty());
    }
    assert(bus::render().empty());
}

void resize_and_world_change() {
    const auto before_resize = publish(1);
    authored_scene::invalidate_layout();
    const auto after_resize = publish(2);
    relay_world();
    expect_group(1, before_resize, false);
    expect_group(2, after_resize);

    const auto before_reset = publish(3);
    scene_source::world_epoch.fetch_add(1);
    const auto after_reset = publish(4);
    relay_world();
    expect_group(3, before_reset, false, true);
    expect_group(4, after_reset);
    assert(bus::render().empty());
}
} // namespace
} // namespace gs
} // namespace ps2

int main() {
    namespace bus = ps2::gs::queue;
    bus::render().start(1u << 20);
    ps2::gs::backlog(false);
    bus::ingress().start(1u << 20);
    ps2::gs::backlog(true);
    ps2::gs::resize_and_world_change();
}
