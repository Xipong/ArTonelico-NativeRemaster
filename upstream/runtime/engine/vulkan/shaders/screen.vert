#version 450
#extension GL_GOOGLE_include_directive : require
#include "raster_vertex_output.glsl"
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };
layout(location=0) in vec2 position;
layout(location=1) in float depth;
layout(location=2) in vec4 color;
layout(location=3) in vec3 st;
layout(location=4) in float fog;
layout(location=5) in uint setup_index;

void screen_vertex(float clip_z, uint shape) {
    precise vec2 p=position/view.xy;
    RasterVertex v=RasterVertex(vec4(p.x*2.0-1.0,1.0-p.y*2.0,clip_z,1.0),
        color,st,fog,setup_index,depth,shape,0u,vec4(0.0),vec4(0.0),
        vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0));
    emit_raster_vertex(v);
}
void main() {
#ifdef AT1_SCREEN_FIELD
    screen_vertex(0.5,uint(gl_InstanceIndex));
#elif defined(AT1_SCREEN_DEPTH)
    screen_vertex(0.5,0u);
#else
    screen_vertex(depth,0u);
#endif
}
