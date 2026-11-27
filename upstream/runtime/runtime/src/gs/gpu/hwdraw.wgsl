// Native PC raster: continuous geometry and exact source texture semantics.
// Depth, alpha tests, blend factors and color masks follow the ordered scene
// commands. Texture inputs are canonical VRAM, authenticated RGBA8 assets,
// or an owned framebuffer snapshot for proven identity feedback.

struct VIn {
    @location(0) pos: vec2<f32>,
    @location(1) z: f32,
    @location(2) col: vec4<f32>,
    @location(3) st: vec3<f32>,
    @location(4) fog: f32,
    @location(5) si: u32,
}

struct VOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) col: vec4<f32>,
    @location(1) st: vec3<f32>,
    @location(2) fog: f32,
    @location(3) @interpolate(flat) si: u32,
    @location(4) depth_delta: f32,
}

@group(0) @binding(0) var<storage, read> setups: array<u32>;
@group(0) @binding(1) var<storage, read> scene_arena: array<u32>;
@group(0) @binding(2) var<uniform> view: vec4<f32>;  // logical width/height, physical height, canonical VRAM sample stride
@group(0) @binding(3) var<storage, read> vram: array<u32>;  // read-only GS texture inputs
@group(0) @binding(4) var<storage, read> tables: array<u32>;  // the swizzle tables of gs.wgsl
@group(0) @binding(5) var<storage, read> clut: array<u32>;  // the palettes, 512 entries per slot
@group(0) @binding(6) var src_tex: texture_2d<f32>;  // source feedback, retained bank, or native CT16
@group(0) @binding(7) var dst_tex: texture_2d<f32>;  // independent ordered RGBA destination snapshot

override ALPHA_ONLY: bool = false;  // the draw that writes only the alpha channel (raw alpha), for shapes that blend with their alpha as the factor
override PABE_PASS: u32 = 0u; // 0 unchanged, 1 alpha bit7 set, 2 clear
override PC_SCENE_RGBA8: bool = false; // on this pipeline binding 1 is the current submit arena
override BMODE: u32 = 0u;  // 0 fixed function, 1 rounding offset, 2/3 floor/ceil(Cs * C), 4 exact GS source-over, 5 general exact material
override BFAC: u32 = 0u;  // the chip's factor C: 0 the shape's alpha, 1 FIX (setup word 9); both count 0x80 as 1.0 and may be larger
override BINV: bool = false;  // BMODE 1: the card's factor for the colour is one minus the blend factor
override RND: f32 = 0.0;  // BMODE 1: the exact blend rounding offset, in channel levels
override DEPTH_ONLY: bool = false;  // the second draw of a shape whose depth write depends on its alpha test: depth only, discards what failed
override STORAGE_DEPTH: bool = false; // ordered read-only depth for authoritative sprite lists

const STRIDE: u32 = 48u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_FST: u32 = 16u;
const F_ATE: u32 = 64u;
const F_ZTE: u32 = 512u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;
const F_FBA: u32 = 4096u;
const F_ABE: u32 = 8u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const CLUT_ENTRIES: u32 = 512u;
const OWNED_IMAGE_LATTICE: u32 = 2048u; // setup[41], matches kOwnedImageLattice
// The host opts in per primitive, not per GS setup (which sprites can share).
const MATERIAL_AF: u32 = 0x80000000u;
const TRUNCATE_TEST_ALPHA: u32 = 0x40000000u;
const VERTEX_SETUP_FLAGS: u32 = MATERIAL_AF | TRUNCATE_TEST_ALPHA;
const AF_MAX_TAPS: u32 = 8u;

fn vertex(v: VIn, clip_z: f32) -> VOut {
    var o: VOut;
    let p = v.pos / view.xy;
    o.pos = vec4<f32>(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, clip_z, 1.0);
    o.col = v.col;
    o.st = v.st;
    o.fog = v.fog;
    o.si = v.si;
    o.depth_delta = v.z;
    return o;
}

@vertex
fn vs(v: VIn) -> VOut { return vertex(v, v.z); }

@vertex
fn vs_depth(v: VIn) -> VOut { return vertex(v, 0.5); }

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn indexed_composite_cell(pos: vec2<f32>, setup: u32) -> vec2<i32> {
    // Recover the integer GS cell at the host sample centre, including the
    // inverse of scene_project_x. Integer arithmetic keeps exact boundaries
    // independent of interpolator rounding, including odd target extents.
    let p = 2 * vec2<i32>(pos) + vec2<i32>(1);
    let width = i32(setups[setup + 46u]);
    let xform = setups[setup + 47u];
    let wide = (xform & 1u) != 0u;
    let shift = bitcast<i32>(xform) >> 1u;
    let n = select(p.x, 4 * p.x - width, wide) * i32(view.x) - 8 * shift * width;
    let d = select(2, 6, wide) * width;
    let x = select(n, n - d + 1, n < 0) / d;
    let y = p.y * i32(view.y) / (2 * i32(view.z));
    // Reflect the integer source cell after undoing projection/placement.
    // Reflecting the continuous UV would still read the next V row too soon.
    let mirror_u = (setups[setup + 41u] & 1024u) != 0u;
    return vec2<i32>(select(x, -x, mirror_u), y) + vec2<i32>(bitcast<i32>(setups[setup + 44u]), bitcast<i32>(setups[setup + 45u]));
}

fn unpack(c: u32) -> vec4<f32> {
    return vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}


// ---- Reading a texel straight from graphics memory (the rules of gs.wgsl: addr, convert, expand16). Everything about a texture sits in the
// setup: the format words of the texture at [25..29] (base, pages per row, table, bits, mask), PSM [14], palette format [16], palette offset
// [17], alpha values [20], palette slot [22].
struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

struct Tex {
    tf: Fmt,
    tpsm: u32,
    cpsm: u32,
    csa: u32,
    cbase: u32,  // first palette entry of this texture: 512 per slot, plus 16 per palette offset for 4-bit textures
    direct_cbp: u32,
    ta0: u32,
    ta1: u32,
    aem: bool,
}

fn load_tex(b: u32) -> Tex {
    var t: Tex;
    t.tf = Fmt(setups[b + 25u], setups[b + 26u], setups[b + 27u], setups[b + 28u], setups[b + 29u]);
    t.tpsm = setups[b + 14u];
    t.cpsm = setups[b + 16u];
    t.csa = setups[b + 17u];
    t.cbase = setups[b + 22u] * CLUT_ENTRIES;
    t.direct_cbp = select(0xffffffffu, setups[b + 44u], (setups[b + 41u] & 128u) != 0u);
    if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
        t.cbase += (t.csa & 15u) * 16u;
    }
    t.ta0 = setups[b + 20u] & 0xFFu;
    t.ta1 = (setups[b + 20u] >> 8u) & 0xFFu;
    t.aem = (setups[b] & F_AEM) != 0u;
    return t;
}

// The chip's address of a texel is a sum of three parts: the page of the x part, the page of the y part, and the position inside the page from a
// table (gs.wgsl, addr()). The two page parts and the table row depend on x or y alone, so a bilinear sample works them out twice, not four times.
struct Axis {
    lo: u32,    // x: position inside the page (column); y: the table row, already shifted by the page width
    page: u32,  // x: byte offset of the page column; y: the memory base plus the byte offset of the page row
}

fn axis_x(t: Tex, x: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    return Axis(x & ((1u << pws) - 1u), (x >> pws) * 8192u);
}

fn axis_y(t: Tex, y: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    let phs = (t.tf.bits >> 4u) & 15u;
    return Axis((y & ((1u << phs) - 1u)) << pws, t.tf.base + (y >> phs) * t.tf.per_row * 8192u);
}

// Word base and packed-lane shift are shared by all subsamples of a guest texel.
fn raw_sub_location(t: Tex, ax: Axis, ay: Axis) -> vec2<u32> {
    let f = t.tf;
    let n = tables[f.table + ay.lo + ax.lo];
    let nbit = (f.bits >> 10u) & 1u;
    let a = ax.page + ay.page + (n >> nbit);
    let shift = (f.bits >> 11u) + (a & ((f.bits >> 8u) & 3u)) * 8u + (n & nbit) * 4u;
    return vec2<u32>(((a & 0x3FFFFFu) >> 2u) * max(1u, u32(view.w)), shift);
}

fn raw_sub_load(t: Tex, addr: vec2<u32>, sub: u32) -> u32 {
    return (vram[addr.x + sub] >> addr.y) & t.tf.mask;
}

fn raw_sub_axes(t: Tex, ax: Axis, ay: Axis, sub: u32) -> u32 {
    return raw_sub_load(t,raw_sub_location(t,ax,ay),sub);
}

fn raw_axes(t: Tex, ax: Axis, ay: Axis) -> u32 {
    return raw_sub_axes(t, ax, ay, 0u);
}

// Identity feedback reads the same physical sample from the owned snapshot.
fn target_raw(x: i32, y: i32) -> u32 {
    let c = vec4<u32>(clamp(textureLoad(src_tex, vec2<i32>(x, y), 0) * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}

// This is an extension only into the new 16:9 screen area. Retain each
// side's own feedback sample: carry the authored attenuation envelope,
// not an extrapolated UV or the color sampled by the authored quad.
fn feedback_apron_gain(pos: vec2<f32>, b: u32) -> f32 {
    let tail = setups[b + 42u];
    let width = setups[tail + 12u];
    let x8 = u32(pos.x) * 8u + 4u;
    if (x8 >= width && x8 <= 7u * width) { return 1.0; }
    let edge = width - min(x8, width) + max(x8, 7u * width) - 7u * width;
    let u = f32(edge) / f32(width);
    let p = vec3<f32>(pos * view.xy / vec2<f32>(f32(width), view.z), 1.0);
    var outside = 0.0;
    for (var i = 0u; i < 4u; i++) {
        let e = tail + 3u*i;
        let plane = bitcast<vec3<f32>>(vec3<u32>(setups[e], setups[e+1u], setups[e+2u]));
        outside = max(outside, dot(plane,p));
    }
    // Keep samples on or near the authored raster edge untouched (including
    // hardware subpixel bins). Feather one guest cell into its complement.
    let matte = smoothstep(0.0625, 1.0625, outside);
    let tint = setups[b + 43u];
    let loss = f32((128u - (tint & 255u)) * (tint >> 24u)) / 16384.0;
    return 1.0 - loss * smoothstep(0.0, 1.0, u) * matte;
}

fn texel_axes(t: Tex, ax: Axis, ay: Axis) -> vec4<f32> {
    return unpack(convert(t, raw_axes(t, ax, ay)));
}

// Native-only indexed draws have no GS palette load. Read their own live
// CSM1 CT32 palette with the permutation of gs.wgsl::clut_read, sample zero.
fn direct_palette(t: Tex, raw: u32) -> u32 {
    var x = raw & 7u;
    var y = (raw & 15u) >> 3u;
    if (t.tpsm == 0x13u || t.tpsm == 0x1bu) {
        let k = raw & 255u;
        let j = (k & ~0x18u) | ((k & 8u) << 1u) | ((k & 16u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    let a = (t.direct_cbp * 256u + tables[y * 64u + x]) & 0x3fffffu;
    return vram[(a >> 2u) * max(1u, u32(view.w))];
}

// convert() for four raw texels at once: issue the four palette reads together.
fn convert4(t: Tex, r: vec4<u32>) -> vec4<u32> {
    if (t.direct_cbp != 0xffffffffu) {
        return vec4<u32>(direct_palette(t, r.x), direct_palette(t, r.y), direct_palette(t, r.z), direct_palette(t, r.w));
    }
    switch t.tpsm {
        case 0x13u, 0x1Bu, 0x14u, 0x24u, 0x2Cu {
            var m = 255u;
            if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
                m = 15u;
            }
            let i = vec4<u32>(t.cbase) + (r & vec4<u32>(m));
            var e = vec4<u32>(clut[i.x], clut[i.y], clut[i.z], clut[i.w]);
            if (t.cpsm != 0u && t.cpsm != 1u) {
                e = vec4<u32>(expand16(e.x, t), expand16(e.y, t), expand16(e.z, t), expand16(e.w, t));
            }
            return e;
        }
        default {
            return vec4<u32>(convert(t, r.x), convert(t, r.y), convert(t, r.z), convert(t, r.w));
        }
    }
}

fn expand16(c: u32, t: Tex) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = t.ta0;
    if ((c & 0x8000u) != 0u) {
        a = t.ta1;
    } else if (t.aem && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn convert(t: Tex, raw: u32) -> u32 {
    if (t.direct_cbp != 0xffffffffu) { return direct_palette(t, raw); }
    switch t.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = t.ta0;
            if (t.aem && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, t);
        }
        case 0x13u, 0x1Bu {
            let e = clut[t.cbase + (raw & 255u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[t.cbase + (raw & 15u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        default {
            return raw;
        }
    }
}

// What the chip does to one pixel: colour (0..255 per channel, as floats), the raw alpha, and, for the dual-source draw, the card's blend factor
// (the shape alpha counted with 0x80 as 1.0, `factor`) and whether the alpha channel is written (`awrite`: 0 where a failed alpha test keeps the old alpha).
struct Shaded {
    rgb: vec3<f32>,
    alpha: f32,
    factor: f32,
    awrite: f32,
}

// Use the native HD sampler's address and filter rules on the same
// packed 8-word descriptor. The host admits only its lossless RGBA8 format
// and proves that all payload words belong to the current immutable arena.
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
}

fn pc_hd_rgb565(v: u32) -> vec3<u32> {
    let r = (v >> 11u) & 31u;
    let g = (v >> 5u) & 63u;
    let b = v & 31u;
    return vec3<u32>((r << 3u) | (r >> 2u), (g << 2u) | (g >> 4u), (b << 3u) | (b >> 2u));
}
fn pc_hd_decode(base: u32, width: u32, fmt: u32, x: u32, y: u32) -> u32 {
    if (fmt == 4u) { return scene_arena[base + y * width + x]; }
    if (fmt < 1u || fmt > 3u) { return 0u; }
    let words = select(4u, 2u, fmt == 1u);
    let at = base + ((y / 4u) * ((width + 3u) / 4u) + x / 4u) * words;
    if (at > arrayLength(&scene_arena) || words > arrayLength(&scene_arena) - at) { return 0u; }
    let c = at + select(2u, 0u, fmt == 1u);
    let a = scene_arena[c] & 65535u;
    let b = scene_arena[c] >> 16u;
    let p = (y & 3u) * 4u + (x & 3u);
    let n = (scene_arena[c + 1u] >> (p * 2u)) & 3u;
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
    if (fmt == 2u) { alpha = ((scene_arena[at + p / 8u] >> ((p % 8u) * 4u)) & 15u) * 17u; }
    if (fmt == 3u) {
        let a0 = scene_arena[at] & 255u;
        let a1 = (scene_arena[at] >> 8u) & 255u;
        let bit = p * 3u;
        // Alpha indices start at bit 16; support the tap crossing the 32-bit boundary.
        var ai = 0u;
        if (bit < 16u) {
            ai = scene_arena[at] >> (16u + bit);
            if (bit > 13u) { ai = ai | (scene_arena[at + 1u] << (16u - bit)); }
        } else { ai = scene_arena[at + 1u] >> (bit - 16u); }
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
    return unpack(pc_hd_decode(t.at, t.size.x, t.format, xy.x, xy.y));
}

fn pc_hd_texture(b: u32) -> SceneTexture {
    let h = setups[b + 42u];
    let size = vec2<u32>(scene_arena[h + 1u], scene_arena[h + 2u]);
    let origin = vec2<i32>(i32(scene_arena[h + 3u]), i32(scene_arena[h + 4u]));
    let base = vec2<u32>(scene_arena[h + 5u], scene_arena[h + 6u]);
    let scale = vec2<i32>(size / base);
    let exp = vec2<u32>(setups[b + 15u] & 255u, setups[b + 15u] >> 8u);
    let modes = setups[b + 7u];
    let mode = vec2<u32>((modes >> 24u) & 3u, (modes >> 26u) & 3u);
    let bounds = vec2<u32>(setups[b + 18u], setups[b + 19u]);
    return SceneTexture(scene_arena[h], scene_arena[h + 7u] & ~256u, size, vec2<i32>(vec2<u32>(1u) << exp), origin, scale,
                        mode, bounds & vec2<u32>(65535u), bounds >> vec2<u32>(16u));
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

fn pc_hd_sample(b: u32, uv: vec2<f32>, linear: bool) -> vec4<f32> {
    let t = pc_hd_texture(b);
    let p = (uv - vec2<f32>(t.origin)) * vec2<f32>(t.scale);
    if (!linear || (scene_arena[setups[b + 42u] + 7u] & 256u) != 0u) {
        var tap = vec2<i32>(floor(p));
        if ((setups[b + 41u] & 4u) != 0u) {
            // Keep subtexel detail inside the guest footprint, then apply
            // addressing. A guest span intentionally crossing the page edge
            // must still repeat; only extra native coverage is excluded.
            let bounds = vec2<u32>(setups[b + 43u], setups[b + 44u]);
            let lo = vec2<i32>(bounds & vec2<u32>(65535u)) * t.scale;
            let hi = (vec2<i32>(bounds >> vec2<u32>(16u)) + 1) * t.scale - 1;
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

fn pc_vram_linear(t: Tex, uv: vec2<f32>, size: vec2<i32>, mode: vec2<u32>, mn: vec2<u32>, mx: vec2<u32>) -> vec4<f32> {
    let center = uv - vec2<f32>(0.5);
    let a = vec2<i32>(floor(center));
    let xa = axis_x(t, u32(wrap_coord(a.x, size.x, mode.x, mn.x, mx.x)));
    let xb = axis_x(t, u32(wrap_coord(a.x + 1, size.x, mode.x, mn.x, mx.x)));
    let ya = axis_y(t, u32(wrap_coord(a.y, size.y, mode.y, mn.y, mx.y)));
    let yb = axis_y(t, u32(wrap_coord(a.y + 1, size.y, mode.y, mn.y, mx.y)));
    let f = center - vec2<f32>(a);
    let c = convert4(t, vec4<u32>(raw_axes(t, xa, ya), raw_axes(t, xb, ya), raw_axes(t, xa, yb), raw_axes(t, xb, yb)));
    let top = mix(unpack(c.x), unpack(c.y), f.x);
    let bottom = mix(unpack(c.z), unpack(c.w), f.x);
    return mix(top, bottom, f.y);
}

fn pc_effect_sample(t: Tex, uv: vec2<f32>, size: vec2<i32>, mode: vec2<u32>, mn: vec2<u32>, mx: vec2<u32>) -> vec4<f32> {
    let n = max(1,i32(sqrt(view.w)));
    let p = uv*f32(n)-vec2<f32>(0.5);
    let a = vec2<i32>(floor(p));
    let f = p-vec2<f32>(a);
    // Floor-divide once per axis, then carry only at the last subsample.
    // Wrap/clamp applies to the guest texel, not the physical subsample.
    let q = (a - select(vec2<i32>(0),vec2<i32>(n-1),a < vec2<i32>(0))) / n;
    let sub = a-q*n;
    let carry = select(vec2<i32>(0),vec2<i32>(1),sub+1 == vec2<i32>(n));
    let sub1 = sub+1-carry*n;
    let x0 = u32(wrap_coord(q.x,size.x,mode.x,mn.x,mx.x));
    let y0 = u32(wrap_coord(q.y,size.y,mode.y,mn.y,mx.y));
    let x1 = u32(wrap_coord(q.x+carry.x,size.x,mode.x,mn.x,mx.x));
    let y1 = u32(wrap_coord(q.y+carry.y,size.y,mode.y,mn.y,mx.y));
    let ax = axis_x(t,x0);
    let ay = axis_y(t,y0);
    let loc = raw_sub_location(t,ax,ay);
    var lx = loc;
    var ly = loc;
    var ay1 = ay;
    if (y1 != y0) {
        ay1 = axis_y(t,y1);
        ly = raw_sub_location(t,ax,ay1);
    }
    var lxy = ly;
    if (x1 != x0) {
        let ax1 = axis_x(t,x1);
        lx = raw_sub_location(t,ax1,ay);
        lxy = lx;
        if (y0 != y1) { lxy = raw_sub_location(t,ax1,ay1); }
    }
    let c00 = unpack(convert(t,raw_sub_load(t,loc,u32(sub.y*n+sub.x))));
    let c10 = unpack(convert(t,raw_sub_load(t,lx,u32(sub.y*n+sub1.x))));
    let c01 = unpack(convert(t,raw_sub_load(t,ly,u32(sub1.y*n+sub.x))));
    let c11 = unpack(convert(t,raw_sub_load(t,lxy,u32(sub1.y*n+sub1.x))));
    let top = c00+(c10-c00)*f.x;
    let bottom = c01+(c11-c01)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

fn effect_floor_div(n: i32, d: i32) -> i32 {
    return select(n, n-d+1, n<0) / d;
}

fn pc_native_effect_axis(p: i32, physical: i32, logical: i32, mode: u32, mn: u32, mx: u32) -> i32 {
    if (mode < 2u && p>=0 && p<physical) { return p; }
    if (mode == 0u) { return p-effect_floor_div(p,physical)*physical; }
    // Determine the guest cell containing the actual physical sample centre.
    // Clamp the guest address while preserving the tap's within-cell phase.
    // At a noninteger density the translated centre can fall between physical
    // samples, so round to the nearest centre inside the addressed cell.
    let q = effect_floor_div((2*p+1)*logical,2*physical);
    let cell = wrap_coord(q,logical,mode,mn,mx);
    if (cell == q) { return p; }
    let at = cell*2*physical+logical-1;
    let first = at/(2*logical);
    let last = (at+2*physical)/(2*logical)-1;
    let shift = effect_floor_div((cell-q)*2*physical+logical,2*logical);
    // A reduced viewport can have no physical centre in this guest cell.
    if (first>last) { return clamp(p+shift,0,physical-1); }
    return clamp(p+shift,first,last);
}

fn pc_native_effect_sample(t: Tex, uv: vec2<f32>, logical: vec2<i32>, mode: vec2<u32>, mn: vec2<u32>, mx: vec2<u32>) -> vec4<f32> {
    let physical = vec2<i32>(textureDimensions(src_tex));
    let p = uv * (vec2<f32>(physical)/vec2<f32>(logical)) - vec2<f32>(0.5);
    let a = vec2<i32>(floor(p));
    let f = p-vec2<f32>(a);
    let x0 = pc_native_effect_axis(a.x,physical.x,logical.x,mode.x,mn.x,mx.x);
    let x1 = pc_native_effect_axis(a.x+1,physical.x,logical.x,mode.x,mn.x,mx.x);
    let y0 = pc_native_effect_axis(a.y,physical.y,logical.y,mode.y,mn.y,mx.y);
    let y1 = pc_native_effect_axis(a.y+1,physical.y,logical.y,mode.y,mn.y,mx.y);
    let c00 = unpack(convert(t,target_raw(x0,y0)&0xffffu));
    let c10 = unpack(convert(t,target_raw(x1,y0)&0xffffu));
    let c01 = unpack(convert(t,target_raw(x0,y1)&0xffffu));
    let c11 = unpack(convert(t,target_raw(x1,y1)&0xffffu));
    let top = c00+(c10-c00)*f.x;
    let bottom = c01+(c11-c01)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

fn pc_owned_tap(tex: Tex, at: u32, size: vec2<u32>, xy: vec2<i32>) -> vec4<f32> {
    let p = vec2<u32>(clamp(xy, vec2<i32>(0), vec2<i32>(size)-1));
    return unpack(convert(tex, scene_arena[at + p.y*size.x + p.x]));
}

fn pc_owned_sample(tex: Tex, at: u32, size: vec2<u32>, uv: vec2<f32>, linear: bool) -> vec4<f32> {
    if (!linear) { return pc_owned_tap(tex, at, size, vec2<i32>(floor(uv))); }
    let center = uv - vec2<f32>(0.5);
    let p = vec2<i32>(floor(center));
    let f = center - vec2<f32>(p);
    let a = pc_owned_tap(tex, at, size, p);
    let c = pc_owned_tap(tex, at, size, p + vec2<i32>(0,1));
    let top = a + (pc_owned_tap(tex, at, size, p + vec2<i32>(1,0)) - a)*f.x;
    let bottom = c + (pc_owned_tap(tex, at, size, p + vec2<i32>(1,1)) - c)*f.x;
    return pc_round_sample(top + (bottom-top)*f.y);
}

// Same signed integer equation as the canonical material semantics. The
// native attachment is authoritative: no conversion through packed VRAM.
fn material_operand(selector: u32, cs: vec3<i32>, cd: vec3<i32>) -> vec3<i32> {
    if (selector == 0u) { return cs; }
    if (selector == 1u) { return cd; }
    return vec3<i32>(0);
}
fn material_color(src: vec4<i32>, dst: vec4<i32>, flags: u32, modes: u32,
                  fix: u32, mask: u32, keep_alpha: bool, ct24: bool) -> vec4<f32> {
    var rgb = src.rgb;
    if ((flags & F_ABE) != 0u && ((flags & F_PABE) == 0u || (src.a & 128) != 0)) {
        let factor = (modes >> 16u) & 3u;
        var c = i32(fix);
        if (factor == 0u) { c = src.a; }
        if (factor == 1u) { c = select(dst.a, 128, ct24); }
        let a = material_operand((modes >> 12u) & 3u,src.rgb,dst.rgb);
        let b = material_operand((modes >> 14u) & 3u,src.rgb,dst.rgb);
        let d = material_operand((modes >> 18u) & 3u,src.rgb,dst.rgb);
        rgb = (((a-b)*c) >> vec3<u32>(7u)) + d;
        if ((flags & F_COLCLAMP) != 0u) {
            rgb = clamp(rgb,vec3<i32>(0),vec3<i32>(255));
        }
    }
    let alpha = (src.a & 255) | select(0,128,(flags & F_FBA) != 0u);
    let preserve = mask | select(0u,0xff000000u,keep_alpha || ct24);
    let lanes = (vec4<u32>(preserve) >> vec4<u32>(0u,8u,16u,24u)) & vec4<u32>(255u);
    let incoming = vec4<u32>(vec4<i32>(rgb,alpha) & vec4<i32>(255));
    let packed_color = (incoming & ~lanes) | (vec4<u32>(dst) & lanes);
    return vec4<f32>(packed_color) / 255.0;
}

fn shade(in: VOut) -> Shaded {
    // WGSL derivatives need uniform control flow, including on helper lanes.
    // Take them before setup-dependent branches and all discard paths.
    let dsx = dpdxFine(in.st);
    let dsy = dpdyFine(in.st);
    let b = (in.si & ~VERTEX_SETUP_FLAGS) * STRIDE;
    let flags = setups[b];
    let modes = setups[b + 7u];
    var material_dst = vec4<i32>(0);
    if (BMODE == 5u) {
        material_dst = vec4<i32>(round(textureLoad(dst_tex,vec2<i32>(in.pos.xy),0)*255.0));
        if ((flags & F_DATE) != 0u &&
            (setups[b+3u] == 1u || ((material_dst.a & 128) != 0) != ((flags & F_DATM) != 0u))) { discard; }
    }
    if (STORAGE_DEPTH) {
        // The target has no native depth ownership. These strips only
        // test it; source and destination survive the shared raster pass.
        let p = vec2<u32>(in.pos.xy);
        let n = max(1u,u32(sqrt(view.w)));
        var z = load_tex(b);
        z.tf = Fmt(setups[b+35u],setups[b+36u],setups[b+37u],setups[b+38u],setups[b+39u]);
        let old = raw_sub_axes(z,axis_x(z,p.x/n),axis_y(z,p.y/n),(p.y%n)*n+p.x%n);
        if (setups[b+42u] < old) { discard; }
    }
    let scan_mask = (modes >> 28u) & 3u;
    if (scan_mask >= 2u) {
        // Use the logical GS row containing the physical pixel centre. An
        // odd render height does not preserve parity of physical rows.
        let row = ((2u * u32(in.pos.y) + 1u) * u32(view.y)) / (2u * u32(view.z));
        if ((row & 1u) == (scan_mask & 1u)) { discard; }
    }
    var r = i32(in.col.x + 0.001);
    var g = i32(in.col.y + 0.001);
    var bl = i32(in.col.z + 0.001);
    // The flat-channel interpolation guard must not push a genuinely
    // fractional vertex alpha across a GS material's coverage threshold.
    let alpha_bias = select(0.001, 0.0, (in.si & TRUNCATE_TEST_ALPHA) != 0u);
    var a = i32(in.col.w + alpha_bias);
    if ((flags & F_TME) != 0u) {
        let tw = setups[b + 15u] & 0xFFu;
        let th = setups[b + 15u] >> 8u;
        var u: f32;
        var vv: f32;
        if ((flags & F_FST) != 0u) {
            u = in.st.x / 16.0;
            vv = in.st.y / 16.0;
        } else {
            var q = in.st.z;
            if (q == 0.0) {
                q = 1.0;
            }
            u = in.st.x / q * f32(1u << tw);
            vv = in.st.y / q * f32(1u << th);
        }
        let mu = (modes >> 24u) & 3u;
        let mv = (modes >> 26u) & 3u;
        let minu = setups[b + 18u] & 0xFFFFu;
        let maxu = setups[b + 18u] >> 16u;
        let minv = setups[b + 19u] & 0xFFFFu;
        let maxv = setups[b + 19u] >> 16u;
        let sw = i32(1u << tw);
        let sh = i32(1u << th);
        let tex = load_tex(b);
        let source = setups[b + 41u];
        if ((source & 32u) != 0u) {
            // Stock 1:1 sprites such as the title's 640x32 upload strips use
            // half-texel endpoints. Native subpixels past the last GS sample
            // must stay on its texel, not wrap into row zero or an atlas neighbour.
            // The original point/linear filter remains in force inside the art.
            let bounds = vec2<u32>(setups[b+42u],setups[b+43u]);
            let lo = vec2<f32>(bounds & vec2<u32>(65535u)) + vec2<f32>(0.5);
            let hi = vec2<f32>(bounds >> vec2<u32>(16u)) + vec2<f32>(0.5);
            let uv = clamp(vec2<f32>(u,vv),lo,hi);
            u=uv.x; vv=uv.y;
        }
        let linear = (flags & F_BILINEAR) != 0u;
        let direct_color = tex.tpsm == 0u || tex.tpsm == 1u || tex.tpsm == 2u || tex.tpsm == 0x0Au;
        let material = (in.si & MATERIAL_AF) != 0u && source == 0u && linear &&
                       (flags & F_ZTE) != 0u && ((modes >> 8u) & 2u) != 0u && (PC_SCENE_RGBA8 || direct_color);
        var dx = vec2<f32>(0.0);
        var dy = vec2<f32>(0.0);
        if (material) {
            if ((flags & F_FST) != 0u) {
                dx = dsx.xy / 16.0;
                dy = dsy.xy / 16.0;
            } else if (in.st.z > 0.0) {
                let inv_q = 1.0 / in.st.z;
                let normalized = in.st.xy * inv_q;
                // Quotient rule on S/Q and T/Q measures the local projected
                // footprint without evaluating a possibly singular neighbour Q.
                let scale = vec2<f32>(f32(sw), f32(sh)) * inv_q;
                dx = (dsx.xy - normalized * dsx.z) * scale;
                dy = (dsy.xy - normalized * dsy.z) * scale;
            }
        }
        var t: vec4<f32>;
        if ((source & 8u) != 0u) {
            // CPU admission proves point UVs with only an exact translation.
            // The snapshot has the exact target extent: keep its native sample,
            // rather than quantizing through a logical GS texel coordinate.
            let shift = vec2<i32>(bitcast<i32>(setups[b+44u]), bitcast<i32>(setups[b+45u]));
            let p = vec2<i32>(in.pos.xy) + shift;
            let c00 = unpack(convert(tex, target_raw(p.x,p.y)));
            if ((flags & F_BILINEAR) == 0u) {
                t = c00;
                if ((source & 512u) != 0u) {
                    t = vec4<f32>(floor(t.rgb * feedback_apron_gain(in.pos.xy,b) + 0.5), t.a);
                }
            } else {
                let rem = vec2<u32>(setups[b+46u],setups[b+47u]);
                let f = vec2<f32>(rem) * (1.0/256.0);
                // Zero phase needs no adjacent tap, including at frame edges.
                let step = vec2<i32>(select(0,1,rem.x!=0u),select(0,1,rem.y!=0u));
                let c10 = unpack(convert(tex,target_raw(p.x+step.x,p.y)));
                let c01 = unpack(convert(tex,target_raw(p.x,p.y+step.y)));
                let c11 = unpack(convert(tex,target_raw(p.x+step.x,p.y+step.y)));
                // Same ordered lerp4 + round/clamp as canonical GS blend4.
                let top = c00 + (c10-c00)*f.x;
                let bottom = c01 + (c11-c01)*f.x;
                t = floor(clamp(top+(bottom-top)*f.y+vec4<f32>(0.5),vec4<f32>(0.0),vec4<f32>(255.0)));
            }
        } else if ((source & 16u) != 0u) {
            let phase = vec2<f32>(bitcast<f32>(setups[b+44u]),bitcast<f32>(setups[b+45u]));
            let uv = vec2<f32>(u,vv)-phase;
            let size = vec2<i32>(sw,sh);
            let mode = vec2<u32>(mu,mv);
            let mn = vec2<u32>(minu,minv);
            let mx = vec2<u32>(maxu,maxv);
            if ((source & 256u) != 0u) {
                t = pc_native_effect_sample(tex,uv,size,mode,mn,mx);
            } else {
                t = pc_effect_sample(tex,uv,size,mode,mn,mx);
            }
        } else if (PC_SCENE_RGBA8) {
            let image = setups[b + 42u];
            if ((source & OWNED_IMAGE_LATTICE) != 0u) {
                // Positions are integer-aligned. Convert hardware pixel
                // centres to the source sprite's compatibility phase. For
                // 1:1 direct color the original sampler snaps whole cells.
                let n = sqrt(view.w);
                let slope = vec2<f32>(dsx.x,dsy.y) * (n/16.0);
                let phase = select(vec2<f32>(0.5),fract(in.pos.xy/n),abs(slope)>=vec2<f32>(0.999));
                let uv = vec2<f32>(u,vv)-slope*phase;
                t = pc_owned_sample(tex,scene_arena[image],vec2<u32>(scene_arena[image+1u],scene_arena[image+2u]),uv,linear);
            } else if (scene_arena[image + 7u] == 0x204u) {
                t = pc_owned_sample(tex,scene_arena[image],vec2<u32>(640,448),vec2<f32>(u,vv),linear);
            } else if (material && (scene_arena[image + 7u] & 256u) == 0u) {
                t = pc_hd_material(b, vec2<f32>(u,vv), dx, dy);
            } else {
                t = pc_hd_sample(b, vec2<f32>(u,vv), linear);
            }
        } else if ((flags & F_BILINEAR) == 0u) {
            var xy = vec2<i32>(floor(vec2<f32>(u, vv)));
            if ((source & 64u) != 0u) {
                xy = indexed_composite_cell(in.pos.xy, b);
            }
            if ((source & 4u) != 0u) {
                let bounds = vec2<u32>(setups[b + 42u], setups[b + 43u]);
                xy = clamp(xy, vec2<i32>(bounds & vec2<u32>(65535u)), vec2<i32>(bounds >> vec2<u32>(16u)));
            }
            let x = u32(wrap_coord(xy.x, sw, mu, minu, maxu));
            let y = u32(wrap_coord(xy.y, sh, mv, minv, maxv));
            t = texel_axes(tex, axis_x(tex, x), axis_y(tex, y));
        } else {
            let uv = vec2<f32>(u, vv);
            let size = vec2<i32>(sw, sh);
            let mode = vec2<u32>(mu, mv);
            let mn = vec2<u32>(minu, minv);
            let mx = vec2<u32>(maxu, maxv);
            var footprint = Footprint(1u, vec2<f32>(0.0));
            if (material) { footprint = pc_material_footprint(dx, dy); }
            if (footprint.count == 1u) {
                t = pc_round_sample(pc_vram_linear(tex, uv, size, mode, mn, mx));
            } else {
                var sum = vec4<f32>(0.0);
                for (var i = 0u; i < footprint.count; i++) {
                    sum += pc_vram_linear(tex, uv + pc_material_offset(footprint, i), size, mode, mn, mx);
                }
                t = pc_round_sample(sum / f32(footprint.count));
            }
        }
        let tr = i32(t.x);
        let tg = i32(t.y);
        let tb = i32(t.z);
        let ta = i32(t.w);
        let tcc = (flags & F_TCC) != 0u;
        switch ((modes >> 20u) & 3u) {
            case 0u {
                r = clamp((tr * r) >> 7u, 0, 255);
                g = clamp((tg * g) >> 7u, 0, 255);
                bl = clamp((tb * bl) >> 7u, 0, 255);
                if (tcc) {
                    a = clamp((ta * a) >> 7u, 0, 255);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                bl = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = clamp(ta + a, 0, 255);
                }
            }
            default {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if ((flags & F_FGE) != 0u) {
        let f = i32(in.fog + 0.001);
        let fc = setups[b + 21u];
        r = (f * r + (255 - f) * i32(fc & 0xFFu)) >> 8u;
        g = (f * g + (255 - f) * i32((fc >> 8u) & 0xFFu)) >> 8u;
        bl = (f * bl + (255 - f) * i32((fc >> 16u) & 0xFFu)) >> 8u;
    }
    // Test the shaded alpha, AFTER texture function and BEFORE FBA writes
    // its forced bit. For split AFAIL draws, only the colour passes use
    // this gate; the depth pass must also see samples from the plain gate.
    if (!DEPTH_ONLY && ((PABE_PASS == 1u && (a & 128) == 0) ||
                        (PABE_PASS == 2u && (a & 128) != 0))) { discard; }
    var keep_alpha = false;
    if ((flags & F_ATE) != 0u) {
        let av = u32(a);
        let aref = setups[b + 8u];
        var ok = false;
        switch (modes & 7u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < aref;
            }
            case 3u {
                ok = av <= aref;
            }
            case 4u {
                ok = av == aref;
            }
            case 5u {
                ok = av >= aref;
            }
            case 6u {
                ok = av > aref;
            }
            default {
                ok = av != aref;
            }
        }
        // what a failed test does is the chip's AFAIL: 0 keep (nothing written), 1 frame only, 2 depth only, 3 colour only.
        // The first draw (colour) drops the pixel for 0 and 2; the depth-only draw drops it for everything but 2.
        let fail = (modes >> 4u) & 3u;
        if (!ok && fail == 3u) {
            keep_alpha = true;
        }
        if (!ok) {
            if (DEPTH_ONLY) {
                if (fail != 2u) {
                    discard;
                }
            } else if (ALPHA_ONLY) {
                if (fail != 1u) {
                    discard;
                }
            } else if (fail == 0u || (fail == 2u && (modes & 7u) != 0u)) {  // (a test that never passes with "depth only on failure" is one draw with the colour mask off: classify() in hwdraw.cpp, the depth must be written)
                discard;
            }
        }
    }
    var s: Shaded;
    var levels = vec3<f32>(f32(r & 255), f32(g & 255), f32(bl & 255));
    s.factor = f32(min(a, 128)) / 128.0;
    if (BMODE == 5u) {
        let color = material_color(vec4<i32>(r,g,bl,a),material_dst,flags,modes,
            setups[b+9u],setups[b+4u],keep_alpha,setups[b+3u] == 1u);
        s.rgb = color.rgb;
        s.alpha = color.a;
        s.awrite = 1.0;
        return s;
    } else if (BMODE == 4u) {
        let dst = vec3<i32>(round(textureLoad(src_tex, vec2<i32>(in.pos.xy), 0).rgb * 255.0));
        let src = vec3<i32>(r, g, bl);
        // As is the shaded GS value, not the clamped WebGPU blend factor.
        // Shift the signed difference before clamping the final RGB.
        levels = vec3<f32>(clamp(dst + (((src - dst) * a) >> vec3<u32>(7u)), vec3<i32>(0), vec3<i32>(255)));
    } else if (BMODE != 0u) {
        let cf = select(a, i32(setups[b + 9u]), BFAC == 1u);  // the chip's factor, 0x80 = 1.0
        if (BMODE >= 2u) {
            // The forms Cs * C added to or taken from the target: the product is computed here as the chip does ((Cs * C) >> 7, taken from below or above) and the card only
            // adds it (its factors are one), so nothing is rounded by the card. A product over 255 saturates the same way in the card.
            let m = vec3<i32>(r & 255, g & 255, bl & 255) * cf + vec3<i32>(select(0, 127, BMODE == 3u));
            levels = vec3<f32>(min(m >> vec3<u32>(7u), vec3<i32>(255)));
        } else if (cf > 0) {
            // The card's blender takes the colour and the factor in 8 bits and rounds to nearest; the chip cuts down. The blend adds Cs * F (F = n / 255), so moving the colour
            // down by RND / F levels (a whole number: the card keeps no fraction of it) moves the result down by about RND, just under half a step.
            let n = floor(f32(min(cf, 128)) * 255.0 / 128.0 + 0.5);
            let fq = select(n, 255.0 - n, BINV) / 255.0;
            if (fq > 0.0) {
                levels = clamp(floor(levels - RND / fq + 0.5), vec3<f32>(0.0), vec3<f32>(255.0));
            }
        }
    }
    s.rgb = levels / 255.0;
    s.alpha = f32((a & 255) | select(0, 128, (flags & F_FBA) != 0u)) / 255.0;  // FBA forces the stored alpha's top bit
    s.awrite = select(1.0, 0.0, keep_alpha);
    return s;
}

fn color(in: VOut) -> vec4<f32> {
    // the output alpha: the card's blend factor when the draw blends with the shape's alpha (the chip counts 0x80 as 1.0), else the alpha itself
    let s = shade(in);
    var out_a = s.alpha;
    if ((setups[(in.si & ~VERTEX_SETUP_FLAGS) * STRIDE + 40u] & 1u) != 0u && !ALPHA_ONLY) {
        out_a = s.factor;
    }
    return vec4<f32>(s.rgb, out_a);
}

@fragment
fn fs(in: VOut) -> @location(0) vec4<f32> { return color(in); }

fn sample_depth(in: VOut) -> f32 {
    let setup = (in.si & ~VERTEX_SETUP_FLAGS) * STRIDE;
    // Same integer comparison and storage as z_at() in gs.wgsl. Keeping
    // the origin out of interpolation preserves sub-unit negative slopes.
    let z = i32(setups[setup + 47u]) + i32(floor(in.depth_delta));
    return f32(z) / 16777216.0;
}

struct DepthOut {
    @location(0) c: vec4<f32>,
    @builtin(frag_depth) z: f32,
}

@fragment
fn fs_depth(in: VOut) -> DepthOut { return DepthOut(color(in), sample_depth(in)); }

//DUAL_BEGIN
// Dual-source blending: output 0 is colour and the RAW alpha, output 1 is the card's blend factor in its three colour channels and the
// "alpha is written" factor in its alpha channel (1 = new alpha, 0 = keep the old one: a pixel that failed an alpha test whose failure mode keeps the alpha).
// The pipeline blends colour with Src1 / OneMinusSrc1 and alpha with Src1Alpha / OneMinusSrc1Alpha, so one draw does what the fallback needs two for.
struct DualOut {
    @location(0) @blend_src(0) c: vec4<f32>,
    @location(0) @blend_src(1) f: vec4<f32>,
}

fn dual_color(in: VOut) -> DualOut {
    let s = shade(in);
    var o: DualOut;
    o.c = vec4<f32>(s.rgb, s.alpha);
    o.f = vec4<f32>(s.factor, s.factor, s.factor, s.awrite);
    return o;
}
@fragment
fn fs_dual(in: VOut) -> DualOut { return dual_color(in); }

struct DualDepthOut {
    @location(0) @blend_src(0) c: vec4<f32>,
    @location(0) @blend_src(1) f: vec4<f32>,
    @builtin(frag_depth) z: f32,
}

@fragment
fn fs_dual_depth(in: VOut) -> DualDepthOut {
    let s = dual_color(in);
    return DualDepthOut(s.c, s.f, sample_depth(in));
}
//DUAL_END
