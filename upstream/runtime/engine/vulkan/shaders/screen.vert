#version 450
#extension GL_GOOGLE_include_directive : require
#include "raster_vertex_output.glsl"
#ifdef AT1_INTERLOCK_DEPTH
#include "screen_setup.glsl"
#else
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };
#endif
layout(location=0) in vec2 position;
layout(location=1) in float depth;
layout(location=2) in vec4 color;
layout(location=3) in vec3 st;
layout(location=4) in float fog;
layout(location=5) in uint setup_index;

void screen_vertex(float clip_z, uint shape) {
#ifdef AT1_SCREEN_TRANSLATED
    // Direct draw firstInstance is a compact, exact translation receipt.
    // The CPU proved this addition matches the selected raster coordinates.
    uint packed=uint(gl_InstanceIndex);
    ivec2 units=ivec2(int(packed&32767u),int((packed>>15u)&32767u))-ivec2(16384);
    precise vec2 shifted=position+vec2(units)*(1.0/64.0);
    precise vec2 p=shifted/view.xy;
#else
    precise vec2 p=position/view.xy;
#endif
    RasterVertex v=RasterVertex(vec4(p.x*2.0-1.0,1.0-p.y*2.0,clip_z,1.0),
        color,st,fog,setup_index,depth,shape,0u,vec4(0.0),vec4(0.0),
        vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0));
    emit_raster_vertex(v);
}
void main() {
#ifdef AT1_INTERLOCK_DEPTH
    uint b=setup_base(setup_index);
    uint maximum=setups[b+23u];
    // A flat source ignores the interpolated delta entirely. A sloped
    // source keeps its full clamp bound rather than assuming that a vertex
    // value bounds every covered raster sample.
    if(setups[b+49u]==0u) maximum=min(maximum,setups[b+48u]);
    precise float clip_z=min(1.0,(float(maximum)+32.0)*(1.0/16777216.0));
    screen_vertex(clip_z,0u);
#elif defined(AT1_SCREEN_FIELD)
    screen_vertex(0.5,uint(gl_InstanceIndex));
#elif defined(AT1_SCREEN_DEPTH)
    screen_vertex(0.5,0u);
#else
    screen_vertex(depth,0u);
#endif
}
