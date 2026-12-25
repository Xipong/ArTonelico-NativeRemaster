#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "blit_uniform.glsl"
layout(set=0,binding=2) uniform texture2D native_scene;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 output_color;

const float SHARPNESS = 0.14;
const float EDGE_SLANT = 0.04;
const float EDGE_REACH = 6.0;
vec3 scene_texel(int x, int y);

// Preserve byte / 255 normalization through weighted averages. A
// direct UNORM load can differ by one float ULP at a half-byte rounding tie.
vec4 rgba8_texel(ivec2 at) {
    return roundEven(texelFetch(native_scene, at, 0) * 255.0) / 255.0;
}

vec4 texel(int x, int y) {
    ivec2 at = clamp(ivec2(x,y),ivec2(0),ivec2(int(blit.width)-1,int(blit.height)-1));
    return rgba8_texel(at);
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
vec4 sample_scene(vec2 uv) {
    vec2 size = vec2(float(blit.width), float(blit.height));
    vec2 t = uv * size;
    vec2 p;
    if ((blit.options & (LOOK_SOFT | LOOK_CUBIC)) != 0u) {
        p = t - 0.5;
    } else {
        vec2 scale = max(floor(vec2(float(blit.out_width), float(blit.out_height)) / size), vec2(1.0));
        vec2 d = fract(t) - 0.5;
        vec2 region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    }
    vec2 origin = floor(p);
    vec2 f = p - origin;
    int x = int(origin.x);
    int y = int(origin.y);
    vec4 top = mix(texel(x, y), texel(x + 1, y), f.x);
    vec4 bottom = mix(texel(x, y + 1), texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

vec3 scene(vec2 uv) {
    return sample_scene(uv).rgb;
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
vec4 catmull_rom(float f) {
    float f2 = f * f;
    float f3 = f2 * f;
    return vec4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
vec4 linear_weights(float u) {
    float b = floor(u);
    float t = u - b;
    if (b < 0.0) { return vec4(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4(0.0, 1.0 - t, t, 0.0); }
    return vec4(0.0, 0.0, 1.0 - t, t);
}

vec3 row4(vec3 a, vec3 b, vec3 c, vec3 d, vec4 w) {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near_weight black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
vec3 sharp_scene(vec2 uv) {
    vec2 size = vec2(float(blit.width), float(blit.height));
    vec2 p = uv * size - 0.5;
    vec2 origin = floor(p);
    vec2 f = p - origin;
    int x = int(origin.x);
    int y = int(origin.y);
    vec3 t00 = scene_texel(x + -1, y + -1);
    vec3 t01 = scene_texel(x + 0, y + -1);
    vec3 t02 = scene_texel(x + 1, y + -1);
    vec3 t03 = scene_texel(x + 2, y + -1);
    vec3 t10 = scene_texel(x + -1, y + 0);
    vec3 t11 = scene_texel(x + 0, y + 0);
    vec3 t12 = scene_texel(x + 1, y + 0);
    vec3 t13 = scene_texel(x + 2, y + 0);
    vec3 t20 = scene_texel(x + -1, y + 1);
    vec3 t21 = scene_texel(x + 0, y + 1);
    vec3 t22 = scene_texel(x + 1, y + 1);
    vec3 t23 = scene_texel(x + 2, y + 1);
    vec3 t30 = scene_texel(x + -1, y + 2);
    vec3 t31 = scene_texel(x + 0, y + 2);
    vec3 t32 = scene_texel(x + 1, y + 2);
    vec3 t33 = scene_texel(x + 2, y + 2);
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    vec2 d = clamp(size / vec2(float(blit.out_width), float(blit.out_height)), vec2(0.0), vec2(0.99));
    vec4 cx = catmull_rom(f.x);
    vec4 cy = catmull_rom(f.y);
    vec4 lx = linear_weights(f.x);
    vec4 ly = linear_weights(f.y);
    vec4 wxm = linear_weights(f.x - d.x);
    vec4 wxp = linear_weights(f.x + d.x);
    vec4 wyn = linear_weights(f.y - d.y);
    vec4 wys = linear_weights(f.y + d.y);
    vec3 c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    vec3 n = row4(t00, t01, t02, t03, lx) * wyn.x + row4(t10, t11, t12, t13, lx) * wyn.y + row4(t20, t21, t22, t23, lx) * wyn.z + row4(t30, t31, t32, t33, lx) * wyn.w;
    vec3 s = row4(t00, t01, t02, t03, lx) * wys.x + row4(t10, t11, t12, t13, lx) * wys.y + row4(t20, t21, t22, t23, lx) * wys.z + row4(t30, t31, t32, t33, lx) * wys.w;
    vec3 w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    vec3 e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    vec3 mn = min(min(min(n, s), min(w, e)), c);
    vec3 mx = max(max(max(n, s), max(w, e)), c);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(0.0001)), vec3(0.0), vec3(1.0)));
    vec3 k = -amp * SHARPNESS;
    return (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
}

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// The colour of one source pixel (no blending between pixels): the cheap read the edge test uses.
vec3 scene_texel(int x, int y) {
    return texel(x,y).rgb;
}

vec3 edge_aa(vec2 uv, vec3 center) {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    vec2 texel_step = 1.0 / vec2(float(blit.width), float(blit.height));
    ivec2 c = ivec2(floor(uv * vec2(float(blit.width), float(blit.height))));
    float nw = luma(scene_texel(c.x - 1, c.y - 1));
    float ne = luma(scene_texel(c.x + 1, c.y - 1));
    float sw = luma(scene_texel(c.x - 1, c.y + 1));
    float se = luma(scene_texel(c.x + 1, c.y + 1));
    float m = luma(scene_texel(c.x, c.y));
    float low = min(m, min(min(nw, ne), min(sw, se)));
    float high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    vec2 direction = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far_weight along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    float ax = abs(direction.x);
    float ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2(-EDGE_REACH), vec2(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    vec3 plain = scene(uv);
    vec3 a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    vec3 b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    float lb = luma(b);
    return center + (((lb < low || lb > high) ? a : b) - plain);
}

// A plain smooth blend of the four source pixels around p (in source pixels, from the corner of the first).
vec3 smooth_at(vec2 p) {
    vec2 origin = floor(p);
    vec2 f = p - origin;
    int x = int(origin.x);
    int y = int(origin.y);
    vec3 top = mix(scene_texel(x, y), scene_texel(x + 1, y), f.x);
    vec3 bottom = mix(scene_texel(x, y + 1), scene_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

// A picture bigger than the window (an upscaled one in a smaller window): the looks above enlarge, and reading a few source pixels
// per screen pixel skips the rest, which put jagged steps along thin edges such as text. Here every screen pixel is the average of
// the source area it covers. Ordinary reductions integrate exact sample_scene coverage;
// extreme/mixed-axis reductions retain 2 to 6 smooth reads each way below.
// The CPU admits the exact float-area path only for bounded reductions.
vec3 float_area_scene(vec2 uv) {
    vec2 size = vec2(float(blit.width), float(blit.height));
    vec2 out_size = vec2(float(blit.out_width), float(blit.out_height));
    vec2 pixel = clamp(floor(uv * out_size), vec2(0.0), out_size - 1.0);
    vec2 lo = pixel * size / out_size;
    vec2 hi = (pixel + 1.0) * size / out_size;
    ivec2 first = ivec2(floor(lo));
    ivec2 last = ivec2(ceil(hi));
    vec3 sum = vec3(0.0);
    for (int y = first.y; y < last.y; y += 1) {
        float wy = min(hi.y, float(y + 1)) - max(lo.y, float(y));
        for (int x = first.x; x < last.x; x += 1) {
            float wx = min(hi.x, float(x + 1)) - max(lo.x, float(x));
            sum += scene_texel(x, y) * (wx * wy);
        }
    }
    return sum / ((hi.x - lo.x) * (hi.y - lo.y));
}

// Extreme or mixed-axis reductions retain the original bounded smooth reads.
vec3 reduced_scene(vec2 uv) {
    vec2 size = vec2(float(blit.width), float(blit.height));
    vec2 footprint = size / vec2(float(blit.out_width), float(blit.out_height));
    ivec2 n = ivec2(clamp(ceil(footprint) + 1.0, vec2(2.0), vec2(6.0)));
    vec2 centre = uv * size - 0.5;
    vec3 sum = vec3(0.0);
    for (int j = 0; j < n.y; j = j + 1) {
        for (int i = 0; i < n.x; i = i + 1) {
            vec2 offset = ((vec2(float(i), float(j)) + 0.5) / vec2(n) - 0.5) * footprint;
            sum = sum + smooth_at(centre + offset);
        }
    }
    return sum / float(n.x * n.y);
}

// At exact 125%, 150% and 200%, each output pixel covers two source texels
// per axis. For ratio (d+1)/d the first index is p + floor(p/d). Keep the
// overlap weights and summation order of the general resolve.
vec3 resolve_four(uvec2 pixel, uvec2 size, uvec2 out_size, uint shift) {
    ivec2 first = ivec2(pixel + (pixel >> uvec2(shift)));
    uvec2 unit = out_size >> uvec2(shift);
    uvec2 phase = pixel & uvec2((1u << shift) - 1u);
    uvec2 near_weight = out_size - phase * unit;
    uvec2 far_weight = size - near_weight;
    vec3 rgb = rgba8_texel(first).rgb * float(near_weight.x * near_weight.y);
    rgb += rgba8_texel(first + ivec2(1, 0)).rgb * float(far_weight.x * near_weight.y);
    rgb += rgba8_texel(first + ivec2(0, 1)).rgb * float(near_weight.x * far_weight.y);
    rgb += rgba8_texel(first + ivec2(1, 1)).rgb * float(far_weight.x * far_weight.y);
    return rgb / float(size.x * size.y);
}

// Output-driven resolve: exact covered GS samples on either reducing axis.
// An equal axis takes one texel only; an enlarging axis retains hard interiors,
// blending only across an original sample_scene boundary. The input is the composited
// GS display field, not an independently blurred depth/UI/alpha surface.
vec3 output_resolve(vec2 uv, uvec2 size, uvec2 out_size) {
    uvec2 pixel = uvec2(clamp(floor(uv * vec2(out_size)), vec2(0.0), vec2(out_size) - 1.0));
    // The host proves the integer-overlap limits and classifies the ratio.
    if (blit.resolve_mode == RESOLVE_EXACT_FIVE_FOUR) { return resolve_four(pixel, size, out_size, 2u); }
    if (blit.resolve_mode == RESOLVE_EXACT_THREE_TWO) { return resolve_four(pixel, size, out_size, 1u); }
    if (blit.resolve_mode == RESOLVE_EXACT_DOUBLE) { return resolve_four(pixel, size, out_size, 0u); }
    uvec2 lo = pixel * size;
    uvec2 hi = lo + size;
    uvec2 first = lo / out_size;
    uvec2 last = (hi - 1u) / out_size;
    vec3 sum = vec3(0.0);
    for (uint y = first.y; y <= last.y; y += 1u) {
        uint wy = min(hi.y, (y + 1u) * out_size.y) - max(lo.y, y * out_size.y);
        for (uint x = first.x; x <= last.x; x += 1u) {
            uint wx = min(hi.x, (x + 1u) * out_size.x) - max(lo.x, x * out_size.x);
            sum += scene_texel(int(x), int(y)) * float(wx * wy);
        }
    }
    return sum / float(size.x * size.y);
}


void main() {
    vec3 c;
    uvec2 size = uvec2(blit.width,blit.height);
    uvec2 out_size = uvec2(blit.out_width,blit.out_height);
#ifdef AT1_DOUBLE_ONLY
    // Use exactly the same resolve arithmetic as the general program.
    // The host proves the 2:1 relation; the constant mode avoids retaining
    // unrelated reconstruction paths in the fragment program.
    uvec2 pixel = uvec2(clamp(floor(uv * vec2(out_size)), vec2(0.0), vec2(out_size) - 1.0));
    output_color = vec4(clamp(resolve_four(pixel,size,out_size,0u),vec3(0.0),vec3(1.0)),1.0);
#else
    if (blit.resolve_mode == RESOLVE_EXACT_AREA || blit.resolve_mode == RESOLVE_EXACT_DOUBLE ||
        blit.resolve_mode == RESOLVE_EXACT_FIVE_FOUR || blit.resolve_mode == RESOLVE_EXACT_THREE_TWO) {
        output_color = vec4(clamp(output_resolve(uv,size,out_size),vec3(0.0),vec3(1.0)),1.0);
        return;
    }
    if (blit.resolve_mode == RESOLVE_FLOAT_AREA) {
        output_color = vec4(clamp(float_area_scene(uv),vec3(0.0),vec3(1.0)),1.0);
        return;
    }
    if (blit.resolve_mode == RESOLVE_BOUNDED_REDUCTION) {
        output_color = vec4(clamp(reduced_scene(uv),vec3(0.0),vec3(1.0)),1.0);
        return;
    }
    if ((blit.options & LOOK_CUBIC) != 0u) c = sharp_scene(uv);
    else c = scene(uv);
    if ((blit.options & LOOK_EDGE_AA) != 0u) c = edge_aa(uv,c);
    output_color = vec4(clamp(c,vec3(0.0),vec3(1.0)),1.0);
#endif
}
