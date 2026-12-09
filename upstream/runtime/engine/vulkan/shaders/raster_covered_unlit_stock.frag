#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_LEVEL_ZERO true
#define AT1_STOCK_MODEL_TRIANGLES
#define AT1_STOCK_MODEL_COVERAGE
#include "raster_ordered_coverage.glsl"
