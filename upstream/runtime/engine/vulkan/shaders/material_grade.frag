#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "material_fragment.glsl"
layout(set=1,binding=0) uniform texture2D field_image;
layout(location=0) out vec4 output_color;

// The scene adapter supplies a transfer curve for the resolved camera. Apply it once
// in display space, before the instruments and the menu are drawn.
void main() {
    vec4 scene = texelFetch(field_image,ivec2(gl_FragCoord.xy),0);
    ivec3 index = ivec3(roundEven(scene.rgb*255.0));
    vec3 graded = vec3(texelFetch(sampler2D(source_image,scene_sampler),ivec2(index.r,0),0).r,
                       texelFetch(sampler2D(source_image,scene_sampler),ivec2(index.g,0),0).g,
                       texelFetch(sampler2D(source_image,scene_sampler),ivec2(index.b,0),0).b);
    output_color=vec4(graded,scene.a);
}
