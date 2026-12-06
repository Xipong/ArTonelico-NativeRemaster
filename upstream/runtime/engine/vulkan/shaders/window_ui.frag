#version 450
#extension GL_GOOGLE_include_directive : require
#include "window_ui_common.glsl"

layout(std430, set=0, binding=2) readonly buffer Atlas { uint atlas[]; };
layout(location=0) flat in uint draw_index;
layout(location=0) out vec4 output_color;

void main() {
    Draw d = draws[draw_index & 4095u];
    vec3 fit = aperture(draw_index, d.side);
    vec2 pixel_step = surface.logical / (surface.physical * fit.z);
    vec2 pixel_lo = (floor(gl_FragCoord.xy) - fit.xy) * pixel_step;
    vec2 pixel_hi = pixel_lo + pixel_step;
    vec2 lo = max(pixel_lo, d.bounds.xy), hi = min(pixel_hi, d.bounds.zw);
    if (any(lessThanEqual(hi, lo))) { output_color = vec4(0.0); return; }
    vec4 color = unpackUnorm4x8(d.rgba);
    float area = pixel_step.x * pixel_step.y;
    if (d.side == 0u) {
        output_color = vec4(color.rgb, color.a * (hi.x-lo.x) * (hi.y-lo.y) / area);
        return;
    }
    bool image_quad = (d.side & 0x80000000u) != 0u;
    vec2 size = vec2(float(d.side & 0x0fffffffu), float(image_quad ? d.height : d.side));
    vec2 source_scale = (d.uv.zw-d.uv.xy) / (d.bounds.zw-d.bounds.xy);
    if (image_quad && (d.side & 0x40000000u) != 0u) {
        // Preserve the authenticated source-centre mapping. Do not contract
        // or reassociate the midpoint arithmetic across the division.
        precise vec2 centre = clamp(pixel_lo + pixel_step * 0.5, d.bounds.xy, d.bounds.zw);
        precise vec2 t = (centre-d.bounds.xy) / (d.bounds.zw-d.bounds.xy);
        precise vec2 source_sample = clamp(d.uv.xy + (d.uv.zw-d.uv.xy) * t, vec2(0.0), size);
        uvec2 xy = min(uvec2(floor(source_sample)), uvec2(size)-uvec2(1u));
        vec4 pixel = unpackUnorm4x8(atlas[d.offset + xy.y * uint(size.x) + xy.x]);
        output_color = vec4(pixel.rgb * color.rgb, pixel.a * color.a * (hi.x-lo.x) * (hi.y-lo.y) / area);
        return;
    }
    vec2 first = (lo-d.bounds.xy)*source_scale+d.uv.xy;
    vec2 last = (hi-d.bounds.xy)*source_scale+d.uv.xy;
    vec2 lower = clamp(min(first,last), vec2(0.0), size);
    vec2 upper = clamp(max(first,last), vec2(0.0), size);
    uvec2 begin = uvec2(floor(lower)), end = uvec2(ceil(upper));
    float alpha = 0.0;
    vec3 rgb = vec3(0.0);
    for (uint y=begin.y; y<end.y; ++y) {
        float wy = min(upper.y,float(y+1u))-max(lower.y,float(y));
        for (uint x=begin.x; x<end.x; ++x) {
            float wx = min(upper.x,float(x+1u))-max(lower.x,float(x));
            uint i = y * uint(size.x) + x;
            if (image_quad) {
                vec4 pixel = unpackUnorm4x8(atlas[d.offset+i]);
                float a = pixel.a * wx * wy;
                alpha += a; rgb += pixel.rgb * a;
            } else {
                float a = float((atlas[d.offset+i/8u] >> ((i%8u)*4u)) & 15u) / 15.0;
                alpha += a * wx * wy;
            }
        }
    }
    if (alpha == 0.0) { output_color = vec4(0.0); return; }
    vec3 ink = image_quad ? rgb / alpha : vec3(1.0);
    output_color = vec4(ink*color.rgb, color.a*alpha/(area*abs(source_scale.x*source_scale.y)));
}
