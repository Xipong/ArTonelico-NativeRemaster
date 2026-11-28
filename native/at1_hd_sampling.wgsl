// Native DDS sampling owns RGBA8/BGRA8 and BC1/2/3 through one immutable
// eight-word image descriptor. The host validates all payload ranges before
// the image reaches this material stage.
fn pc_hd_wrap(p: i32, scale: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u { return ((p % (size * scale)) + size * scale) % (size * scale); }
        case 1u { return clamp(p, 0, size * scale - 1); }
        case 2u { return clamp(p, i32(mn) * scale, max(i32(mn) * scale, (i32(mx) + 1) * scale - 1)); }
        default {
            let t = select(p / scale, (p - scale + 1) / scale, p < 0);
            return i32((u32(t) & mn) | mx) * scale + p - t * scale;
        }
    }
}

struct SceneTexture {
    at: u32,
    format: u32,
    size: vec2<u32>,
    source: vec2<i32>,
    origin: vec2<i32>,
    scale: vec2<i32>,
    mode: vec2<u32>,
    mn: vec2<u32>,
    mx: vec2<u32>,
    resident: bool,
}

fn pc_image_word(resident: bool,at: u32) -> u32 {
    if(resident) {return texture_pixels[at];}
    return scene_arena[at];
}
fn pc_image_length(resident: bool) -> u32 {
    if(resident) {return arrayLength(&texture_pixels);}
    return arrayLength(&scene_arena);
}

fn pc_hd_rgb565(v: u32) -> vec3<u32> {
    let r = (v >> 11u) & 31u;
    let g = (v >> 5u) & 63u;
    let b = v & 31u;
    return vec3<u32>((r << 3u) | (r >> 2u), (g << 2u) | (g >> 4u), (b << 3u) | (b >> 2u));
}
fn pc_hd_decode(base: u32, width: u32, fmt: u32, x: u32, y: u32,resident: bool) -> u32 {
    if (fmt == 4u || fmt == 5u) {
        let pixel=pc_image_word(resident,base+y*width+x);
        if(fmt==5u) { return (pixel&0xff00ff00u)|((pixel&255u)<<16u)|((pixel>>16u)&255u); }
        return pixel;
    }
    if (fmt < 1u || fmt > 3u) { return 0u; }
    let words = select(4u, 2u, fmt == 1u);
    let at = base + ((y / 4u) * ((width + 3u) / 4u) + x / 4u) * words;
    if (at > pc_image_length(resident) || words > pc_image_length(resident) - at) { return 0u; }
    let c = at + select(2u, 0u, fmt == 1u);
    let a = pc_image_word(resident,c) & 65535u;
    let b = pc_image_word(resident,c) >> 16u;
    let p = (y & 3u) * 4u + (x & 3u);
    let n = (pc_image_word(resident,c + 1u) >> (p * 2u)) & 3u;
    let ca = pc_hd_rgb565(a);
    let cb = pc_hd_rgb565(b);
    var rgb = ca;
    var alpha = 255u;
    if (n == 1u) { rgb = cb; }
    if (n >= 2u) {
        if (fmt == 1u && a <= b) {
            rgb = (ca + cb) / 2u;
            if (n == 3u) { rgb = vec3<u32>(0u); alpha = 0u; }
        } else {
            rgb = (ca * select(1u, 2u, n == 2u) + cb * select(2u, 1u, n == 2u)) / 3u;
        }
    }
    if (fmt == 2u) { alpha = ((pc_image_word(resident,at + p / 8u) >> ((p % 8u) * 4u)) & 15u) * 17u; }
    if (fmt == 3u) {
        let a0 = pc_image_word(resident,at) & 255u;
        let a1 = (pc_image_word(resident,at) >> 8u) & 255u;
        let bit = p * 3u;
        // Alpha indices start at bit 16; support the tap crossing the 32-bit boundary.
        var ai = 0u;
        if (bit < 16u) {
            ai = pc_image_word(resident,at) >> (16u + bit);
            if (bit > 13u) { ai = ai | (pc_image_word(resident,at + 1u) << (16u - bit)); }
        } else { ai = pc_image_word(resident,at + 1u) >> (bit - 16u); }
        ai = ai & 7u;
        alpha = a0;
        if (ai == 1u) { alpha = a1; }
        if (ai >= 2u) {
            if (a0 > a1) { alpha = ((8u - ai) * a0 + (ai - 1u) * a1) / 7u; }
            else if (ai < 6u) { alpha = ((6u - ai) * a0 + (ai - 1u) * a1) / 5u; }
            else { alpha = select(255u, 0u, ai == 6u); }
        }
    }
    // PCSX2 replacement files already carry raw GS alpha (opaque 0x80 in this pack).
    return rgb.x | (rgb.y << 8u) | (rgb.z << 16u) | (alpha << 24u);
}

fn pc_hd_tap(t: SceneTexture, p: vec2<i32>) -> vec4<f32> {
    let offset = t.origin * t.scale;
    let x = pc_hd_wrap(p.x + offset.x, t.scale.x, t.source.x, t.mode.x, t.mn.x, t.mx.x) - offset.x;
    let y = pc_hd_wrap(p.y + offset.y, t.scale.y, t.source.y, t.mode.y, t.mn.y, t.mx.y) - offset.y;
    let xy = vec2<u32>(clamp(vec2<i32>(x,y), vec2<i32>(0), vec2<i32>(t.size) - 1));
    return unpack(pc_hd_decode(t.at,t.size.x,t.format,xy.x,xy.y,t.resident));
}

fn pc_hd_texture(b: u32) -> SceneTexture {
    let h = setups[b + 42u];
    let resident=(setups[b+41u]&524288u)!=0u;
    let size = vec2<u32>(pc_image_word(resident,h + 1u), pc_image_word(resident,h + 2u));
    let origin = vec2<i32>(i32(pc_image_word(resident,h + 3u)), i32(pc_image_word(resident,h + 4u)));
    let base = vec2<u32>(pc_image_word(resident,h + 5u), pc_image_word(resident,h + 6u));
    let scale = vec2<i32>(size / base);
    let exp = vec2<u32>(setups[b + 15u] & 255u, setups[b + 15u] >> 8u);
    let modes = setups[b + 7u];
    let mode = vec2<u32>((modes >> 24u) & 3u, (modes >> 26u) & 3u);
    let bounds = vec2<u32>(setups[b + 18u], setups[b + 19u]);
    return SceneTexture(pc_image_word(resident,h), pc_image_word(resident,h + 7u) & ~256u, size, vec2<i32>(vec2<u32>(1u) << exp), origin, scale,
                        mode, bounds & vec2<u32>(65535u), bounds >> vec2<u32>(16u),resident);
}

fn pc_hd_linear(t: SceneTexture, p: vec2<f32>) -> vec4<f32> {
    let center = p - vec2<f32>(0.5);
    let a = vec2<i32>(floor(center));
    let f = center - vec2<f32>(a);
    let c00 = pc_hd_tap(t,a);
    let c10 = pc_hd_tap(t,a+vec2<i32>(1,0));
    let c01 = pc_hd_tap(t,a+vec2<i32>(0,1));
    let c11 = pc_hd_tap(t,a+vec2<i32>(1,1));
    let top = c00 + (c10-c00)*f.x;
    let bottom = c01 + (c11-c01)*f.x;
    return top + (bottom-top)*f.y;
}

fn pc_round_sample(c: vec4<f32>) -> vec4<f32> {
    return floor(clamp(c + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
}

struct Footprint {
    count: u32,
    step: vec2<f32>,
}

fn pc_material_footprint(dx: vec2<f32>, dy: vec2<f32>) -> Footprint {
    // dx,dy are columns of the screen-to-texel Jacobian. The eigenvectors
    // of J*transpose(J) are in texture space, unlike a max(dx,dy) estimate
    // which misses foreshortening when both screen axes have similar lengths.
    let single = Footprint(1u, vec2<f32>(0.0));
    if (!(all(abs(dx) <= vec2<f32>(1e8)) && all(abs(dy) <= vec2<f32>(1e8)))) { return single; }
    let xx = dx.x*dx.x + dy.x*dy.x;
    let yy = dx.y*dx.y + dy.y*dy.y;
    let xy2 = 2.0 * (dx.x*dx.y + dy.x*dy.y);
    let d = xx - yy;
    let gap = length(vec2<f32>(d, xy2));
    let major = sqrt(0.5 * (xx + yy + gap));
    if (major < 1.5) { return single; }
    // det(J) = major * minor; avoid cancellation in the smaller eigenvalue.
    let minor = abs(dx.x*dy.y - dx.y*dy.x) / major;
    // Only this base level exists: bound the span as well as the number of
    // bilinear samples, and leave near-isotropic footprints on the old path.
    let span = min(major, f32(AF_MAX_TAPS));
    let ratio = span / max(1.0, minor);
    if (!(ratio >= 1.5)) { return single; }
    let axis = normalize(select(vec2<f32>(xy2, gap-d), vec2<f32>(gap+d, xy2), d >= 0.0));
    // The ratio decides whether to filter, not how often to sample this
    // base level. With no coarser mip, e.g. an 8x2 footprint at 4 taps
    // steps by two texels and can read only one phase of a repeating pattern.
    let count = u32(ceil(span));
    return Footprint(count, axis * (span / f32(count)));
}

fn pc_material_offset(f: Footprint, i: u32) -> vec2<f32> {
    // Midpoints of equal intervals; the furthest possible centre is 3.5
    // texels away. The stock path's host proof includes the bilinear fringe.
    return clamp((f32(i) - f32(f.count - 1u)*0.5) * f.step, vec2<f32>(-3.5), vec2<f32>(3.5));
}

fn pc_hd_sample(b: u32, uv: vec2<f32>, linear: bool,world_bounds: vec4f) -> vec4<f32> {
    let t = pc_hd_texture(b);
    let p = (uv - vec2<f32>(t.origin)) * vec2<f32>(t.scale);
    if (!linear || (pc_image_word(t.resident,setups[b+42u]+7u) & 256u) != 0u) {
        var tap = vec2<i32>(floor(p));
        if ((setups[b + 41u] & 4u) != 0u) {
            // Keep subtexel detail inside the guest footprint, then apply
            // addressing. A guest span intentionally crossing the page edge
            // must still repeat; only extra native coverage is excluded.
            let bounds = vec2<u32>(setups[b + 43u], setups[b + 44u]);
            var lo = vec2<i32>(bounds & vec2<u32>(65535u)) * t.scale;
            var hi = (vec2<i32>(bounds >> vec2<u32>(16u)) + 1) * t.scale - 1;
            if((setups[b+41u]&262144u)!=0u) {
                lo=(vec2i(world_bounds.xy)-t.origin)*t.scale;
                hi=(vec2i(world_bounds.zw)+vec2i(1)-t.origin)*t.scale-vec2i(1);
            }
            tap = clamp(tap, lo, hi);
        }
        return pc_hd_tap(t, tap);
    }
    return pc_round_sample(pc_hd_linear(t, p));
}

fn pc_hd_material(b: u32, uv: vec2<f32>, dx: vec2<f32>, dy: vec2<f32>) -> vec4<f32> {
    let t = pc_hd_texture(b);
    let scale = vec2<f32>(t.scale);
    let p = (uv - vec2<f32>(t.origin)) * scale;
    let footprint = pc_material_footprint(dx * scale, dy * scale);
    if (footprint.count == 1u) { return pc_round_sample(pc_hd_linear(t, p)); }
    var sum = vec4<f32>(0.0);
    for (var i = 0u; i < footprint.count; i++) {
        sum += pc_hd_linear(t, p + pc_material_offset(footprint, i));
    }
    return pc_round_sample(sum / f32(footprint.count));
}
