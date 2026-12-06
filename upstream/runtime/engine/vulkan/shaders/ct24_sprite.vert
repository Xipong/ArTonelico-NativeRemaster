#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "screen_setup.glsl"
layout(location=0) in vec2 position;
layout(location=1) in float depth;
layout(location=2) in vec4 color;
layout(location=3) in vec3 st;
layout(location=5) in uint setup_index;
layout(location=0) noperspective out vec4 sprite_color;
layout(location=1) noperspective out vec2 fixed_uv;
layout(location=2) flat out uint setup;
invariant gl_Position;
void main() {
    vec2 p=position/view.xy;
    gl_Position=vec4(p.x*2.0-1.0,p.y*2.0-1.0,depth,1.0);
    sprite_color=color;
    fixed_uv=st.xy;
    setup=setup_base(setup_index);
}
