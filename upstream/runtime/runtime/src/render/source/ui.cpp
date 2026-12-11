#include "internal.hpp"
#include "picture.hpp"
#include "queue_payload.hpp"
#include "ui_storage.hpp"
#include "at1_system_menu.hpp"
#include "at1_pc_settings_render.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_window_ui.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/system.hpp"
#include <cstdio>
#include <stdexcept>
#include <type_traits>
#include <variant>

namespace ps2::renderer::source {

// Two full 4x dense canvases are the ordinary resident budget. The
// independent storage owner takes overflow without a disk operation on EE.
constexpr auto max_raster_bytes = std::size_t(at1::native_ui::max_canvas_width) *
    at1::native_ui::max_canvas_height * 4 * 4 * sizeof(std::uint32_t);
AsyncRasterSpool &ui_rasters() {
    // The diagnostic owner must outlive the asynchronous storage worker.
    if(hitch_history::enabled())(void)hitch_history::history();
    static AsyncRasterSpool spool{2*max_raster_bytes,4*max_raster_bytes};
    return spool;
}
RasterSnapshot capture_ui_raster(at1::native_ui::Canvas &canvas) {
    return ui_rasters().capture(canvas.rgba,[frame=frame_count()](std::size_t bytes,auto write) {
        const hitch_history::Scope io("ui-raster-write","storage",frame,bytes);
        write();
    });
}
void restore_ui_raster(at1::native_ui::Canvas &canvas,RasterSnapshot &raster) {
    if(raster.deferred()) {
        raster.restore(canvas.rgba,[](std::size_t bytes,const auto &read) {
            const hitch_history::Scope io("ui-raster-read","graphics",0,bytes);
            read();
        });
    }
}
using NativeUiWork=std::variant<at1::native_ui::Canvas,at1::window_ui::Canvas>;
struct QueuedUi {
    authored_scene::transport::Stamp stamp;
    RasterSnapshot raster;
    NativeUiWork work;
};
struct QueuedNumbers {
    authored_scene::transport::Stamp stamp;
    at1::battle_numbers::Draw draw;
};
static_assert(std::is_trivially_copyable_v<QueuedNumbers> && sizeof(QueuedNumbers)<=sizeof(QueuedPicture));
authored_scene::transport::Stamp native_ui_stamp() {
    // Surface selection and source material state are ordered with the draw.
    // The window canvas additionally binds its own drawable revision.
    return {scene_source::world_epoch.load(std::memory_order_acquire),1};
}

bool publish_native_ui(NativeUiWork &&work) {
    if(queue::role()!=queue::Role::Emulation)return false;
    QueuedUi item{native_ui_stamp(),{},std::move(work)};
    if(auto *canvas=std::get_if<at1::native_ui::Canvas>(&item.work)) {
        item.raster=capture_ui_raster(*canvas);
    }
    post_fifo_payload({queue::kNativeUi,0,0},std::move(item));
    return true;
}
std::uint64_t g_native_ui_accepted = 0, g_native_ui_refused = 0;
void retire_battle_numbers(const at1::battle_numbers::Draw &draw);
bool render_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if (!gpu::draw_battle_numbers(gpu::canvas_target(g_state.ctx[0]),draw)) return false;
    retire_battle_numbers(draw);
    return true;
}
bool submit_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if(!queue::active())return render_battle_numbers(draw);
    if(queue::role()!=queue::Role::Emulation)return false;
    post_fifo_payload({queue::kNativeUi,0,1},QueuedNumbers{native_ui_stamp(),draw});
    return true;
}
bool render_native_ui(const at1::native_ui::Canvas &canvas) {
    const char *reason=nullptr;
    const bool accepted=gpu::draw_native_ui(gpu::canvas_target(g_state.ctx[0]),canvas,&reason);
    if (accepted) {
        if (!g_native_ui_accepted++) std::fprintf(stderr, "[at1-native-ui] source-bound draw replaced; native canvas %ux%u at %d,%d\n", canvas.width, canvas.height, canvas.x, canvas.y);
    } else {
        if (!g_native_ui_refused++)
            std::fprintf(stderr,"[native-ui] canvas rejected: %s (%ux%u at %d,%d)\n",
                reason?reason:"native renderer",canvas.width,canvas.height,canvas.x,canvas.y);
    }
    return accepted;
}
bool render_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket,
                     bool blocked) {
    if (blocked) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,ticket);
        return false;
    }
    return gpu::dialogue_scope(edge,ticket);
}
bool submit_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    if (!queue::active())return render_dialogue(edge,ticket,false);
    if (queue::role()!=queue::Role::Emulation)return false;
    // A begin that was admitted must have its exact finish/cancel delivered.
    // The guest cannot retry a closing edge after leaving the source scope.
    // These are ordered required commands, not optional effect admission.
    queue::render().post({queue::kNativeDialogue, 0, std::uint32_t(edge), ticket});
    return true;
}

bool submit_native_ui(at1::native_ui::Canvas canvas) {
    if(!at1::native_ui::valid(canvas))return false;
    if(!queue::active())return render_native_ui(canvas);
    return publish_native_ui(std::move(canvas));
}

enum class WindowUiResult { staged, obsolete, refused };
WindowUiResult render_window_ui(const at1::window_ui::Canvas &canvas) {
    const bool staged=gpu::draw_window_ui(canvas);
    if(!staged) {
        // The drawable can change during staging. Check after a refusal so a
        // raced resize retires only this layer; source material stays ordered.
        return at1::window_ui::same_display(canvas.space.display,at1::window_ui::display())
            ? WindowUiResult::refused : WindowUiResult::obsolete;
    }
    return WindowUiResult::staged;
}
bool submit_window_ui(at1::window_ui::Canvas canvas) {
    if(!at1::window_ui::valid(canvas))return false;
    if(!queue::active())return render_window_ui(canvas)!=WindowUiResult::refused;
    return publish_native_ui(std::move(canvas));
}

void consume_native_ui(const queue::Header &header) {
    const authored_scene::transport::Stamp current{graphics_world_epoch(),1};
    if (header.arg1==1) {
        const auto &numbers=queue::render().front_operand<QueuedNumbers>();
        if (header.bytes || header.arg0) throw std::logic_error("invalid native battle numbers marker");
        if (numbers.stamp!=current) gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
        else if (!render_battle_numbers(numbers.draw)) throw std::runtime_error("owned native battle numbers draw refused");
        return;
    }
    if(header.bytes || header.arg1)throw std::logic_error("invalid native UI marker");
    auto item=std::move(queue::render().front_operand<QueuedUi>());
    if(header.arg0)throw std::logic_error("native UI overtook an unfinished material transfer");
    if(item.stamp!=current) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
    } else if(const auto *window=std::get_if<at1::window_ui::Canvas>(&item.work)) {
        if(render_window_ui(*window)==WindowUiResult::refused)
            throw std::runtime_error("owned native window canvas draw refused");
    } else {
        auto &canvas=std::get<at1::native_ui::Canvas>(item.work);
        restore_ui_raster(canvas,item.raster);
        if(!render_native_ui(canvas))throw std::runtime_error("owned native canvas draw refused");
    }
}
void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {
    // Other screen authors can inherit the glyph atlas and source-over blend.
    scene_source::WorldMaterial material;
    auto &context=material.values.contexts[0];
    using C=scene_source::WorldMaterialContext;
    context.fields=C::texture|C::blend;
    context.texture_value=draw.texture.tex0;
    context.texture_mask=scene_source::material_texture_fields;
    context.replaces_image=true;
    context.blend_value=0x44;
    material.image_source=draw.texture.image;
    material.palette_source=draw.texture.palette;
    apply_world_material(material);
    g_primitives+=draw.row.glyphs();
}
void start_ui_storage() { (void)ui_rasters(); }
void print_ui_storage_stats() {
    if(queue::active()) {
        const auto &spool=ui_rasters();
        std::fprintf(stderr,"[ui-raster-storage] resident=%llu pending=%llu peak_pending=%llu written=%llu failures=%llu\n",
            static_cast<unsigned long long>(spool.resident_bytes()),
            static_cast<unsigned long long>(spool.pending_bytes()),
            static_cast<unsigned long long>(spool.peak_pending_bytes()),
            static_cast<unsigned long long>(spool.written_bytes()),
            static_cast<unsigned long long>(spool.failed_writes()));
    }
}

void install_ui_consumers() {
    at1_system_menu::chrome_cold_descriptor.store(at1_system_menu::cold_chrome_descriptor,std::memory_order_release);
    at1_system_menu::chrome_submitter.store(at1_system_menu::submit_chrome,std::memory_order_release);
    at1::native_ui::install(submit_native_ui, at1_system_menu::rasterize_pc_glyph);
    at1::dialogue_scene::source_now.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return !g_options.widescreen || frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::dialogue_scene::enqueue.store(submit_dialogue,std::memory_order_release);
    at1::battle_numbers::submitter.store(submit_battle_numbers,std::memory_order_release);
    at1::hud_source::frame_provider.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::window_ui::install(submit_window_ui);
}

} // namespace ps2::renderer::source
