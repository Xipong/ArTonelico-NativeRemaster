#pragma once
#include "../../async_raster_spool.hpp"
#include "at1_native_ui.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_window_ui.hpp"
#include "../authored_scene.hpp"
#include <variant>

namespace ps2::renderer::source {
using RasterSnapshot = AsyncRasterSpool::Snapshot;
RasterSnapshot capture_ui_raster(at1::native_ui::Canvas &canvas);
void restore_ui_raster(at1::native_ui::Canvas &canvas, RasterSnapshot &raster);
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
void enqueue_ui(QueuedUi &&);
void enqueue_ui(QueuedNumbers &&);
void consume_canvas(QueuedUi &);
void consume_numbers(const QueuedNumbers &);
scene_source::WorldMaterial number_material(const at1::battle_numbers::Draw &);
void install_ui_consumers();
}
