const SHARPNESS: f32 = 0.14;
// Smooth edges: how slanted an edge must be (smaller direction part / larger one) and how far along it the blend may reach.
const EDGE_SLANT: f32 = 0.04;
const EDGE_REACH: f32 = 6.0;

struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
}

@group(0) @binding(0) var point_sampler: sampler;
@group(0) @binding(1) var<uniform> blit: Blit;
@group(0) @binding(2) var native_scene: texture_2d<f32>;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

fn vs_triangle(i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut { return vs_triangle(i); }

// Preserve WGSL's byte / 255 normalization through weighted averages. A
// direct UNORM load can differ by one float ULP at a half-byte rounding tie.
fn rgba8_texel(at: vec2i) -> vec4f {
    return round(textureLoad(native_scene, at, 0) * 255.0) / 255.0;
}

fn texel(x: i32, y: i32) -> vec4<f32> {
    let at = clamp(vec2<i32>(x,y),vec2<i32>(0),vec2<i32>(i32(blit.width)-1,i32(blit.height)-1));
    return rgba8_texel(at);
}

// Three ways to enlarge the picture to the window (bit 2 below). Sharp (the default of bit 1 = 0): every PS2 pixel stays a hard square and only
// its border blends, the way an emulator shows it. Soft (bit 1): a plain smooth blend between neighbouring pixels everywhere,
// which is closest to what a TV did to the picture. Sharp (bit 2): see sharp_scene.
fn sample(uv: vec2<f32>) -> vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let t = uv * size;
    var p: vec2<f32>;
    if ((blit.options & 6u) != 0u) {
        p = t - 0.5;
    } else {
        let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
        let d = fract(t) - 0.5;
        let region = 0.5 - 0.5 / scale;
        p = floor(t) + (d - clamp(d, -region, region)) * scale;
    }
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(texel(x, y), texel(x + 1, y), f.x);
    let bottom = mix(texel(x, y + 1), texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

fn scene(uv: vec2<f32>) -> vec3<f32> {
    return sample(uv).rgb;
}

// Catmull-Rom weights (the cubic that passes through every source pixel and has a little overshoot at edges) for the four source
// pixels at offsets -1, 0, 1, 2 around a position with fraction f. Published in 1974; this is the textbook polynomial.
fn catmull_rom(f: f32) -> vec4<f32> {
    let f2 = f * f;
    let f3 = f2 * f;
    return vec4<f32>(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// Bilinear weights over the four source columns (or rows) -1, 0, 1, 2 around the pixel at floor(p), for a position u (in pixels
// from floor(p), between -1 and 2).
fn linear_weights(u: f32) -> vec4<f32> {
    let b = floor(u);
    let t = u - b;
    if (b < 0.0) { return vec4<f32>(1.0 - t, t, 0.0, 0.0); }
    if (b < 1.0) { return vec4<f32>(0.0, 1.0 - t, t, 0.0); }
    return vec4<f32>(0.0, 0.0, 1.0 - t, t);
}

fn row4(a: vec3<f32>, b: vec3<f32>, c: vec3<f32>, d: vec3<f32>, w: vec4<f32>) -> vec3<f32> {
    return a * w.x + b * w.y + c * w.z + d * w.w;
}

// Sharp look: a Catmull-Rom cubic enlargement (text and the health bar keep their edges, unlike a plain blend), then a light
// contrast-adaptive sharpening: the pixel is pushed away from the average of its four neighbours on the screen, less where the
// neighbourhood is already near black or white (so that edges do not get halos). Written from the public description of the idea
// (the amount follows how much room there is to the nearest of 0 and 1), not from any source code.
// The 4x4 source pixels around the position are read once (16 reads; the soft look reads 4) into named variables (an array that is
// indexed while running was slower on the Intel chip), and the cubic and the four neighbour blends are all taken from them.
fn sharp_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let p = uv * size - 0.5;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let t00 = scene_texel(x + -1, y + -1);
    let t01 = scene_texel(x + 0, y + -1);
    let t02 = scene_texel(x + 1, y + -1);
    let t03 = scene_texel(x + 2, y + -1);
    let t10 = scene_texel(x + -1, y + 0);
    let t11 = scene_texel(x + 0, y + 0);
    let t12 = scene_texel(x + 1, y + 0);
    let t13 = scene_texel(x + 2, y + 0);
    let t20 = scene_texel(x + -1, y + 1);
    let t21 = scene_texel(x + 0, y + 1);
    let t22 = scene_texel(x + 1, y + 1);
    let t23 = scene_texel(x + 2, y + 1);
    let t30 = scene_texel(x + -1, y + 2);
    let t31 = scene_texel(x + 0, y + 2);
    let t32 = scene_texel(x + 1, y + 2);
    let t33 = scene_texel(x + 2, y + 2);
    // one screen pixel in source pixels (at most one source pixel, so the neighbours stay inside the 4x4 block)
    let d = clamp(size / vec2<f32>(f32(blit.out_width), f32(blit.out_height)), vec2<f32>(0.0), vec2<f32>(0.99));
    let cx = catmull_rom(f.x);
    let cy = catmull_rom(f.y);
    let lx = linear_weights(f.x);
    let ly = linear_weights(f.y);
    let wxm = linear_weights(f.x - d.x);
    let wxp = linear_weights(f.x + d.x);
    let wyn = linear_weights(f.y - d.y);
    let wys = linear_weights(f.y + d.y);
    let c = row4(t00, t01, t02, t03, cx) * cy.x + row4(t10, t11, t12, t13, cx) * cy.y + row4(t20, t21, t22, t23, cx) * cy.z + row4(t30, t31, t32, t33, cx) * cy.w;
    let n = row4(t00, t01, t02, t03, lx) * wyn.x + row4(t10, t11, t12, t13, lx) * wyn.y + row4(t20, t21, t22, t23, lx) * wyn.z + row4(t30, t31, t32, t33, lx) * wyn.w;
    let s = row4(t00, t01, t02, t03, lx) * wys.x + row4(t10, t11, t12, t13, lx) * wys.y + row4(t20, t21, t22, t23, lx) * wys.z + row4(t30, t31, t32, t33, lx) * wys.w;
    let w = row4(t00, t01, t02, t03, wxm) * ly.x + row4(t10, t11, t12, t13, wxm) * ly.y + row4(t20, t21, t22, t23, wxm) * ly.z + row4(t30, t31, t32, t33, wxm) * ly.w;
    let e = row4(t00, t01, t02, t03, wxp) * ly.x + row4(t10, t11, t12, t13, wxp) * ly.y + row4(t20, t21, t22, t23, wxp) * ly.z + row4(t30, t31, t32, t33, wxp) * ly.w;
    let mn = min(min(min(n, s), min(w, e)), c);
    let mx = max(max(max(n, s), max(w, e)), c);
    let amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3<f32>(0.0001)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let k = -amp * SHARPNESS;
    return (c + (n + s + w + e) * k) / (1.0 + 4.0 * k);
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

// The colour of one source pixel (no blending between pixels): the cheap read the edge test uses.
fn scene_texel(x: i32, y: i32) -> vec3<f32> {
    return texel(x,y).rgb;
}

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    // The edge test reads the five source pixels around this one (one read each, instead of a smooth
    // blend per neighbour): most of the picture is flat and stops here, so this is what the picture costs.
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let c = vec2<i32>(floor(uv * vec2<f32>(f32(blit.width), f32(blit.height))));
    let nw = luma(scene_texel(c.x - 1, c.y - 1));
    let ne = luma(scene_texel(c.x + 1, c.y - 1));
    let sw = luma(scene_texel(c.x - 1, c.y + 1));
    let se = luma(scene_texel(c.x + 1, c.y + 1));
    let m = luma(scene_texel(c.x, c.y));
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    // The dotted noise the first version left along hard edges (health bar ends, text) came from here: an edge that is nearly
    // straight up/down or left/right got a direction of up to 8 source pixels, so the blend reached far along the edge and pulled in
    // unrelated dark and bright pixels as dots and ticks. A straight edge has no stairs to smooth, so it is left alone, and the
    // reach along a slanted one is at most EDGE_REACH source pixels.
    let ax = abs(direction.x);
    let ay = abs(direction.y);
    if (min(ax, ay) < max(max(ax, ay) * EDGE_SLANT, reduce)) { return center; }
    direction = clamp(direction / (min(ax, ay) + reduce), vec2<f32>(-EDGE_REACH), vec2<f32>(EDGE_REACH)) * texel_step;
    // The blends along the edge are taken from the plain smooth blend (4 reads each; the cubic would cost 16 each), and what they change
    // against the plain blend at this pixel is added to `center`. For the soft and crisp looks `center` is that blend itself, so the
    // result is the blend along the edge; for Sharp the cubic and the sharpening stay (text stays crisp) and the stairs are smoothed on top.
    let plain = scene(uv);
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return center + (select(b, a, lb < low || lb > high) - plain);
}

// A plain smooth blend of the four source pixels around p (in source pixels, from the corner of the first).
fn smooth_at(p: vec2<f32>) -> vec3<f32> {
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(scene_texel(x, y), scene_texel(x + 1, y), f.x);
    let bottom = mix(scene_texel(x, y + 1), scene_texel(x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

// A picture bigger than the window (an upscaled one in a smaller window): the looks above enlarge, and reading a few source pixels
// per screen pixel skips the rest, which put jagged steps along thin edges such as text. Here every screen pixel is the average of
// the source area it covers. Ordinary reductions integrate exact sample coverage;
// extreme/mixed-axis reductions retain 2 to 6 smooth reads each way below.
fn reduced_scene(uv: vec2<f32>) -> vec3<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let footprint = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    // Resolve actual high-resolution raster samples, not a second bilinear
    // reconstruction. In UHD, X is often already 1:1 while only Y shrinks;
    // smoothing X here erased native detail even with a full-width target.
    // Bound work for pathological tiny windows, retaining the old bounded
    // reconstruction below for >8:1 reduction or a mixed enlargement axis.
    if (all(footprint >= vec2<f32>(1.0)) && all(footprint <= vec2<f32>(8.0))) {
        let out_size = vec2<f32>(f32(blit.out_width), f32(blit.out_height));
        let pixel = clamp(floor(uv * out_size), vec2<f32>(0.0), out_size - 1.0);
        let lo = pixel * size / out_size;
        let hi = (pixel + 1.0) * size / out_size;
        let first = vec2<i32>(floor(lo));
        let last = vec2<i32>(ceil(hi));
        var sum = vec3<f32>(0.0);
        for (var y = first.y; y < last.y; y += 1) {
            let wy = min(hi.y, f32(y + 1)) - max(lo.y, f32(y));
            for (var x = first.x; x < last.x; x += 1) {
                let wx = min(hi.x, f32(x + 1)) - max(lo.x, f32(x));
                sum += scene_texel(x, y) * (wx * wy);
            }
        }
        return sum / ((hi.x - lo.x) * (hi.y - lo.y));
    }
    let n = vec2<i32>(clamp(ceil(footprint) + 1.0, vec2<f32>(2.0), vec2<f32>(6.0)));
    let centre = uv * size - 0.5;
    var sum = vec3<f32>(0.0);
    for (var j = 0; j < n.y; j = j + 1) {
        for (var i = 0; i < n.x; i = i + 1) {
            let offset = ((vec2<f32>(f32(i), f32(j)) + 0.5) / vec2<f32>(n) - 0.5) * footprint;
            sum = sum + smooth_at(centre + offset);
        }
    }
    return sum / f32(n.x * n.y);
}

// At exact 125%, 150% and 200%, each output pixel covers two source texels
// per axis. For ratio (d+1)/d the first index is p + floor(p/d). Keep the
// overlap weights and summation order of the general resolve.
fn resolve_four(pixel: vec2u, size: vec2u, out_size: vec2u, shift: u32) -> vec3f {
    let first = vec2i(pixel + (pixel >> vec2u(shift)));
    let unit = out_size >> vec2u(shift);
    let phase = pixel & vec2u((1u << shift) - 1u);
    let near = out_size - phase * unit;
    let far = size - near;
    var rgb = rgba8_texel(first).rgb * f32(near.x * near.y);
    rgb += rgba8_texel(first + vec2i(1, 0)).rgb * f32(far.x * near.y);
    rgb += rgba8_texel(first + vec2i(0, 1)).rgb * f32(near.x * far.y);
    rgb += rgba8_texel(first + vec2i(1, 1)).rgb * f32(far.x * far.y);
    return rgb / f32(size.x * size.y);
}

// Output-driven resolve: exact covered GS samples on either reducing axis.
// An equal axis takes one texel only; an enlarging axis retains hard interiors,
// blending only across an original sample boundary. The input is the composited
// GS display field, not an independently blurred depth/UI/alpha surface.
fn output_resolve(uv: vec2<f32>, size: vec2<u32>, out_size: vec2<u32>) -> vec3<f32> {
    let pixel = vec2<u32>(clamp(floor(uv * vec2<f32>(out_size)), vec2<f32>(0.0), vec2<f32>(out_size) - 1.0));
    // Bounded work for tiny windows. DISPLAY is at most 2048*6 per axis;
    // guard the interval products as well as the number of loop iterations.
    if (any(out_size > vec2<u32>(65535u)) || any(size > out_size * 8u)) { return reduced_scene(uv); }
    let extra = size - out_size;
    if (all(extra * 4u == out_size)) { return resolve_four(pixel, size, out_size, 2u); }
    if (all(extra * 2u == out_size)) { return resolve_four(pixel, size, out_size, 1u); }
    if (all(extra == out_size)) { return resolve_four(pixel, size, out_size, 0u); }
    let lo = pixel * size;
    let hi = lo + size;
    let first = lo / out_size;
    let last = (hi - 1u) / out_size;
    var sum = vec3<f32>(0.0);
    for (var y = first.y; y <= last.y; y += 1u) {
        let wy = min(hi.y, (y + 1u) * out_size.y) - max(lo.y, y * out_size.y);
        for (var x = first.x; x <= last.x; x += 1u) {
            let wx = min(hi.x, (x + 1u) * out_size.x) - max(lo.x, x * out_size.x);
            sum += scene_texel(i32(x), i32(y)) * f32(wx * wy);
        }
    }
    return sum / f32(size.x * size.y);
}

struct AreaVertex {
    @builtin(position) position: vec4f,
    @location(0) first_uv: vec2f,
    @location(1) pixel: vec2f,
    @location(2) @interpolate(flat) period_mask: u32,
    @location(3) @interpolate(flat) unit: f32,
}

@vertex
fn vs_area(@builtin(vertex_index) i: u32) -> AreaVertex {
    let screen = vs_triangle(i);
    let uv = screen.uv;
    let period = select(4u, 2u, blit.width * 2u == blit.out_width * 3u);
    return AreaVertex(screen.position,
        uv - 0.5 / vec2f(vec2u(blit.width, blit.height)),
        uv * vec2f(vec2u(blit.out_width, blit.out_height)),
        period - 1u, 1.0 / f32(period + 1u));
}

// A 5:4 or 3:2 area average has byte denominator 25 or 9, so it cannot
// round at a half-byte. Four point samples retain that exact 8-bit result.
// A half-source-texel shift places the coordinate inside the first texel
// in every phase, including the last output column and row.
@fragment
fn fs_area(in: AreaVertex) -> @location(0) vec4f {
    let weight = vec2f((vec2u(in.pixel) & vec2u(in.period_mask)) + vec2u(1u)) * in.unit;
    let a = textureSampleLevel(native_scene, point_sampler, in.first_uv, 0.0).rgb;
    let b = textureSampleLevel(native_scene, point_sampler, in.first_uv, 0.0, vec2i(1, 0)).rgb;
    let c = textureSampleLevel(native_scene, point_sampler, in.first_uv, 0.0, vec2i(0, 1)).rgb;
    let d = textureSampleLevel(native_scene, point_sampler, in.first_uv, 0.0, vec2i(1, 1)).rgb;
    return vec4f(mix(mix(a, b, weight.x), mix(c, d, weight.x), weight.y), 1.0);
}

// Equal extents map every viewport pixel centre to its retained scene texel.
@fragment
fn fs_native_size(in: VertexOut) -> @location(0) vec4f {
    return vec4f(textureSampleLevel(native_scene, point_sampler, in.uv, 0.0).rgb, 1.0);
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    var c: vec3<f32>;
    let size = vec2<u32>(blit.width, blit.height);
    let out_size = vec2<u32>(blit.out_width, blit.out_height);
    if ((blit.options & 0x80000000u) != 0u && any(size > out_size)) {
        return vec4<f32>(clamp(output_resolve(in.uv, size, out_size), vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    if (blit.width > blit.out_width + blit.out_width / 16u || blit.height > blit.out_height + blit.out_height / 16u) {
        return vec4<f32>(clamp(reduced_scene(in.uv), vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    if ((blit.options & 4u) != 0u) {
        c = sharp_scene(in.uv);
    } else {
        c = scene(in.uv);
    }
    if ((blit.options & 1u) != 0u) { c = edge_aa(in.uv, c); }
    return vec4<f32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}

