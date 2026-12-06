#include "screen_setup.glsl"
#include "raster_depth.glsl"
layout(location=0) in vec2 position;
layout(location=1) in float raster_z;
layout(location=2) in vec4 color;
layout(location=5) in uint setup_index;
layout(location=0) flat out vec4 fill_color;
layout(location=1) flat out uint integer_depth;
invariant gl_Position;

uint solid_depth(uint b) { return min(setups[b+48u],setups[b+23u]); }

void emit_solid(uint b, uint z, float clip_depth) {
    vec2 p = position/view.xy;
    uint alpha = uint(color.a) | ((setups[b]&4096u)!=0u ? 128u : 0u);
    gl_Position = vec4(p*2.0-1.0,clip_depth,1.0);
    fill_color = vec4(color.rgb,float(alpha))/255.0;
    integer_depth = z;
}
