#include "internal.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_surface_source.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include <cstring>
#include <exception>
#include <stdexcept>
#include <vector>

namespace ps2::renderer {
using namespace source;

namespace {

std::atomic<std::uint32_t> g_state_done{0};
std::exception_ptr g_state_error;

void native_display_state(ps2::state::Stream &s,std::uint64_t world_epoch) {
    namespace display=::at1::display_resources;
    bool active=g_native_display_control.has_value();
    s.pod(active);
    if(!active) {
        if(s.loading()) {
            session_timing::session.clear_image();
            g_native_display_control.reset();g_native_display_render.reset();
        }
        return;
    }
    auto turn=g_native_display_control.value_or(display::Turn{});
    auto resources=turn.resources ? *turn.resources : display::DisplayResources{};
    s.pod(resources.object);s.pod(resources.lifetime);
    for(auto &id:resources.colors)s.pod(id.value);
    s.pod(resources.depth.value);
    s.pod(resources.spec.width);s.pod(resources.spec.height);
    s.pod(resources.spec.color);s.pod(resources.spec.depth);
    s.pod(resources.scanout.width);s.pod(resources.scanout.height);
    s.pod(resources.scanout.interlaced);s.pod(resources.scanout.frame_mode);
    s.pod(turn.serial);s.pod(turn.source_counter);s.pod(turn.draw_bank);s.pod(turn.present_bank);
    s.pod(turn.viewport.left);s.pod(turn.viewport.top);s.pod(turn.viewport.width);s.pod(turn.viewport.height);
    s.pod(turn.clear.enabled);s.pod(turn.clear.rgba);s.pod(turn.clear.depth);s.pod(turn.initializing);
    if(s.loading()) {
        // The source Owner is restored before the renderer. Reserve the same semantic
        // IDs here as well; this control value owns its immutable copy and
        // cannot accidentally bind the later source Owner's current turn.
        display::Owner restored;
        restored.restore({resources,turn.serial,turn.clear,true},
            world_epoch);
        turn.resources=restored.current();
        if(!valid_native_display(turn))throw std::runtime_error("invalid native display control state");
        session_timing::session.image_selected(g_render_frame, turn.resources->epoch,
            turn.resources->lifetime, turn.serial, turn.source_counter);
        g_native_display_control=std::move(turn);
        g_native_display_render=g_native_display_control;
    }
}

void world_material_state(ps2::state::Stream &s) {
    for(auto &binding:g_world_material_bindings) {
        const auto image_state=[&](auto &image) {
            s.pod(image.object);s.pod(image.part);s.pod(image.bank);
            if(s.loading() && !at1_tim2_transfer::SourceIdentity{image.object,image.part,image.bank}.valid())
                throw std::runtime_error("invalid native material image state");
        };
        for(auto *image:{&binding.image,&binding.palette.image}) {
            image_state(*image);
        }
        for(auto &mip:binding.mips)image_state(mip);
        auto &palette=binding.palette;
        s.pod(palette.first);s.pod(palette.count);s.pod(palette.row);s.pod(palette.column);s.pod(palette.order);
        if(s.loading() && palette && (palette.image.part!=1 || palette.first>=512 ||
           (palette.count!=16 && palette.count!=256) || palette.row>1023 || palette.column>1008 ||
           palette.order>scene_source::PaletteSource::Order::index8))
            throw std::runtime_error("invalid native material palette state");
        s.pod(binding.surface);
        if(s.loading() && binding.surface && (binding.image || binding.palette))
            throw std::runtime_error("conflicting native material resources");
    }
}

void native_surface_state(ps2::state::Stream &s,std::uint64_t world_epoch) {
    namespace surface=::at1::surface_resources;
    auto resources=s.saving() ? surface::snapshot() : std::vector<surface::Resources>{};
    auto selected=s.saving() ? at1_surface_source::snapshot() : at1_surface_source::Snapshot{};
    s.tag("offscreen-owners");
    s.pod(selected.surface);
    s.vec(resources,[&](auto &r) {
        s.pod(r.object);s.pod(r.lifetime);s.pod(r.color.value);s.pod(r.depth.value);
        s.pod(r.spec.width);s.pod(r.spec.height);s.pod(r.spec.color);s.pod(r.spec.depth);
    });
    if(s.loading()) {
        surface::restore(resources,world_epoch);
        at1_surface_source::restore(selected);
        g_native_surface.reset();
        for(const auto &[object,lease]:surface::owners) {
            if(g_state.ctx[0].native_color==lease->color.value)g_native_surface=lease;
            for(auto &binding:g_world_material_bindings)
                if(binding.surface==lease->color.value)binding.surface_lease=lease;
        }
    }
}

struct CheckpointRequest {
    ps2::state::Stream &stream;
    std::uint64_t source_frame,world_epoch;
    at1_tim2_transfer::Publications *receipts;
};
void render_state(const CheckpointRequest &request) {
    auto &s=request.stream;
    // Saving reads ordered host state and surface_state joins the producing
    // submission for missing planes. A restore also replaces live owners.
    if (s.loading()) {
        flush_and_wait();
        g_render_frame=request.source_frame;
        last_draw_seal=g_render_frame;
        draw_trace::source_frame.reset();
    }
    // Schema 54 stored the active context in bit 9 of the first raster word.
    std::uint64_t context=std::uint64_t(g_second_material_context)<<9;
    s.pod(context);
    if(s.loading())g_second_material_context=(context&(1u<<9))!=0;
    s.pod(g_state);
    world_material_state(s);
    native_display_state(s,request.world_epoch);
    native_surface_state(s,request.world_epoch);
    ++g_setup_generation;
    s.pod(g_primitives);
    gpu::image_state(s,request.receipts);
    if(s.loading() && gpu_on()) {
        gpu::restore_display(g_native_display_control ? &*g_native_display_control : nullptr);
    }
    gpu::surface_state(s);
}

}

void serve_state(const void *payload) {
    std::uintptr_t target;
    std::memcpy(&target, payload, sizeof target);
    try {
        render_state(*reinterpret_cast<const CheckpointRequest *>(target));
    } catch (...) {
        g_state_error = std::current_exception();
    }
    g_state_done.fetch_add(1, std::memory_order_release);
    queue::notify(g_state_done);
}

void state(ps2::state::Stream &s,at1_tim2_transfer::Publications *receipts) {
    s.tag("native-scene");
    const CheckpointRequest request{s,frame_count(),scene_source::world_epoch.load(std::memory_order_acquire),receipts};
    if(!queue::producing())throw std::logic_error("renderer checkpoint requires the EE producer");
    g_state_error = {};
    const auto seen = g_state_done.load(std::memory_order_acquire);
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(&request);
    const hitch_history::Scope wait("render-state-transfer","ee",frame_count(),seen);
    queue::render().post_boundary({queue::kState, 0, 0, target});
    while (g_state_done.load(std::memory_order_acquire) == seen) queue::wait(g_state_done, seen);
    if (g_state_error) std::rethrow_exception(g_state_error);
}

}
