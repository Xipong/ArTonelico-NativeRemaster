#include "screen_setup.glsl"
layout(location=0) noperspective in vec4 sprite_color;
layout(location=1) noperspective in vec2 fixed_uv;
layout(location=2) flat in uint setup;
#ifndef AT1_CT24_ORDERED
layout(location=0) out vec4 output_color;
#endif
