#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_fragment.glsl"
layout(location=0) out vec4 output_color;
layout(location=1) out uint exact_depth;
void main() {
    // The hardware depth test and this output use the same rasterized Z.
    exact_depth = uint(clamp(roundEven(gl_FragCoord.z*16777216.0),0.0,16777215.0));
    output_color = source_color();
}
