#pragma once
#include "../../async_raster_spool.hpp"
#include "at1_native_ui.hpp"

namespace ps2::renderer::source {
using RasterSnapshot = AsyncRasterSpool::Snapshot;
RasterSnapshot capture_ui_raster(at1::native_ui::Canvas &canvas);
void restore_ui_raster(at1::native_ui::Canvas &canvas, RasterSnapshot &raster);
void install_ui_consumers();
}
