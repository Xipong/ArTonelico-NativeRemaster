#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_LOCAL_COLOR
#include "material_coverage.glsl"
void main() {
    output_color = compose_coverage(any(notEqual(read_source(),vec4(0.0))) ? 1.0 : 0.0);
}
