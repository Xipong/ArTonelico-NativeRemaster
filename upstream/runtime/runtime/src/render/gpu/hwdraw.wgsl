// Immutable material values are native Vulkan push constants. Shader programs
// are compiled once for their vertex/attachment signature, never for a fade or gate.
struct RasterParameters {
    alpha_only:u32,
    pabe_pass:u32,
    pc_scene_rgba8:u32,
    bmode:u32,
    bfac:u32,
    binv:u32,
    rnd:u32,
    depth_only:u32,
    fused_afail:u32,
    hardware_z:u32,
    pc_material:u32,
    pc_coverage:u32,
    pc_exact_texel_filter:u32,
    pc_premultiply:u32,
    pc_factor_alpha:u32,
    world_path:u32,
}
var<immediate> raster:RasterParameters;

// Native PC raster: continuous geometry and exact source texture semantics.
// Depth, alpha tests, blend factors and color masks follow the ordered scene
// commands. Texture inputs are decoded native images, authenticated DDS
// assets, or explicit immutable views of rendered native attachments.

struct VOut {
    @invariant @builtin(position) pos: vec4<f32>, // shared raster edges across material/Z pipelines
    @location(0) @interpolate(linear) col: vec4<f32>,
    @location(1) @interpolate(linear) st: vec3<f32>,
    @location(2) @interpolate(linear) fog: f32,
    @location(3) @interpolate(flat) si: u32,
    @location(4) @interpolate(linear) depth_delta: f32,
    @location(5) @interpolate(flat) field_index: u32,
    @location(7) @interpolate(flat) world_depth_origin_plus_one: u32,
    @location(8) @interpolate(flat) world_uv_bounds: vec4f,
    @location(9) @interpolate(flat) line_xy: vec4f,
    @location(10) @interpolate(flat) line_st0: vec4f,
    @location(11) @interpolate(flat) line_st1: vec4f,
    @location(12) @interpolate(flat) line_color0: vec4f,
    @location(13) @interpolate(flat) line_color1: vec4f,
    @location(14) @interpolate(flat) line_info: vec4f,
}

@group(0) @binding(0) var<storage, read> setups: array<u32>;
@group(0) @binding(2) var<uniform> view: vec4<f32>;  // logical width/height and physical height
@group(0) @binding(4) var decoded_tex: texture_2d<f32>; // immutable decoded native RGBA
@group(0) @binding(5) var decoded_sampler: sampler;
@group(0) @binding(6) var src_tex: texture_2d<f32>;  // independent native source image or frozen source snapshot
@group(0) @binding(7) var dst_tex: texture_2d<f32>;  // immutable destination at this primitive's ordered frontier
@group(2) @binding(6) var current_integer_depth: texture_storage_2d<r32uint,read>;
@group(1) @binding(6) var current_color: texture_storage_2d<rgba8unorm,read>;
@group(0) @binding(8) var dst_depth: texture_2d<u32>; // exact integer Z at the same frontier

// PC materials consume an authored source image and a coverage policy. Their
// fragment program never reads the destination color or a second Z plane.

const STRIDE: u32 = 60u;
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
const F_DTHE: u32 = 65536u;

// The host opts in per primitive, not per GS setup (which sprites can share).
const MATERIAL_AF: u32 = 0x80000000u;
const TRUNCATE_TEST_ALPHA: u32 = 0x40000000u;
// Storage-page descriptors have aligned word offsets, while Screen keeps
// its packed setup indices. Carry the World offset through the flat varying
// so every primitive in a shared material bucket reads its own descriptor.
const WORLD_SETUP_WORDS: u32 = 0x20000000u;
const VERTEX_SETUP_FLAGS: u32 = MATERIAL_AF | TRUNCATE_TEST_ALPHA | WORLD_SETUP_WORDS;
const AF_MAX_TAPS: u32 = 8u;

fn setup_base(si: u32) -> u32 {
    let value=si&~VERTEX_SETUP_FLAGS;
    return select(value*STRIDE,value,(si&WORLD_SETUP_WORDS)!=0u);
}

// An ordinary billboard carries its original sample coordinates through the
// rasterizer. Discrete points, lines and floor polygons use their full interface.
struct FieldBillboard {
    @invariant @builtin(position) pos: vec4f,
    @location(0) @interpolate(linear) col: vec4f,
    @location(1) @interpolate(linear) st: vec3f,
    @location(2) @interpolate(linear) fog: f32,
    @location(3) @interpolate(flat) si: u32,
    @location(4) @interpolate(linear) depth_delta: f32,
    @location(7) @interpolate(flat) world_depth_origin_plus_one: u32,
    @location(8) @interpolate(flat) world_uv_bounds: vec4f,
}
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
    let sampling = setups[setup + 41u];
    var x: i32;
    let projection = setups[setup + 50u];
    if (projection > 1u) {
        // Custom charts store the projected placement delta, not the
        // historical 16:9 integer phase. 1u still denotes no relocation.
        let placement = select(bitcast<f32>(xform), 0.0, xform == 1u);
        let target_x = f32(p.x-width) * view.x / (2.0 * f32(width)) - placement;
        x = i32(floor(target_x / bitcast<f32>(projection) + 0.5 * view.x));
    } else {
        let wide = (xform & 1u) != 0u;
        let shift = bitcast<i32>(xform) >> 1u;
        let n = select(p.x, 4 * p.x - width, wide) * i32(view.x) - 8 * shift * width;
        let d = select(2, 6, wide) * width;
        x = select(n, n - d + 1, n < 0) / d;
    }
    let ny = p.y * i32(view.y);
    let dy = 2 * i32(view.z);
    var y = ny / dy;
    // Reflect the integer source cell after undoing projection/placement.
    // Reflecting the continuous UV would still read the next V row too soon.
    let mirror_u = (sampling & 1024u) != 0u;
    let mirror_v = (sampling & 8192u) != 0u;
    let cell=vec2<i32>(select(x, -x, mirror_u), select(y,-y,mirror_v)) + vec2<i32>(bitcast<i32>(setups[setup + 44u]), bitcast<i32>(setups[setup + 45u]));
    return cell/select(1,2,(sampling&16384u)!=0u);
}

fn unpack(c: u32) -> vec4<f32> {
    return vec4<f32>(vec4<u32>(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}


// Packed source formats are decoded once by the resource importer. Only
// direct native attachment reads need TEXA expansion here.
struct Tex {
    tpsm: u32,
    ta0: u32,
    ta1: u32,
    aem: bool,
}
fn load_tex(b: u32) -> Tex {
    return Tex(setups[b+14u],setups[b+20u]&255u,(setups[b+20u]>>8u)&255u,(setups[b]&F_AEM)!=0u);
}

// Identity feedback reads the same physical sample from the owned snapshot.
fn target_raw(x: i32, y: i32) -> u32 {
    let c = vec4<u32>(clamp(textureLoad(src_tex, vec2<i32>(x, y), 0) * 255.0 + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0)));
    return c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}

// 0/1 preserve the classic/16:9 setup ABI.
fn scene_x_scale(projection: u32) -> f32 {
    if (projection == 0u) { return 1.0; }
    if (projection == 1u) { return 0.75; }
    return bitcast<f32>(projection);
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
    keep_depth: bool,
}

// BEGIN HD SAMPLING
// Replacement texels are immutable sampled images. Authored battle captions
// share the chart and use their submit-local RGBA8 payload.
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
    format: u32,
    size: vec2<u32>,
    source: vec2<i32>,
    origin: vec2<i32>,
    scale: vec2<i32>,
    mode: vec2<u32>,
    mn: vec2<u32>,
    mx: vec2<u32>,
}

fn pc_hd_load(xy: vec2u) -> vec4f {
    return round(textureLoad(decoded_tex,vec2i(xy),0)*255.0);
}

fn pc_hd_tap(t: SceneTexture, p: vec2<i32>) -> vec4<f32> {
    let offset = t.origin * t.scale;
    let x = pc_hd_wrap(p.x + offset.x, t.scale.x, t.source.x, t.mode.x, t.mn.x, t.mx.x) - offset.x;
    let y = pc_hd_wrap(p.y + offset.y, t.scale.y, t.source.y, t.mode.y, t.mn.y, t.mx.y) - offset.y;
    let xy = vec2<u32>(clamp(vec2<i32>(x,y), vec2<i32>(0), vec2<i32>(t.size) - 1));
    return pc_hd_load(xy);
}

fn pc_hd_texture(b: u32) -> SceneTexture {
    let h = b + 53u;
    let size = vec2<u32>(setups[h], setups[h + 1u]);
    let origin = vec2<i32>(i32(setups[h + 2u]), i32(setups[h + 3u]));
    let base = vec2<u32>(setups[h + 4u], setups[h + 5u]);
    let scale = vec2<i32>(size / base);
    let exp = vec2<u32>(setups[b + 15u] & 255u, setups[b + 15u] >> 8u);
    let modes = setups[b + 7u];
    let mode = vec2<u32>((modes >> 24u) & 3u, (modes >> 26u) & 3u);
    let bounds = vec2<u32>(setups[b + 18u], setups[b + 19u]);
    return SceneTexture(setups[h + 6u], size, vec2<i32>(vec2<u32>(1u) << exp), origin, scale,
                        mode, bounds & vec2<u32>(65535u), bounds >> vec2<u32>(16u));
}

fn pc_hd_direct(t: SceneTexture) -> bool {
    return all(t.mode<vec2u(2)) && all(t.origin==vec2i(0)) &&
        all(t.size==vec2u(t.source*t.scale)) && all(textureDimensions(decoded_tex)==t.size);
}

fn pc_hd_filtered(p: vec2f,size: vec2u) -> vec4f {
    return textureSampleLevel(decoded_tex,decoded_sampler,p/vec2f(size),0.0)*255.0;
}

fn pc_hd_linear(t: SceneTexture, p: vec2<f32>, direct: bool) -> vec4<f32> {
    if(direct) {return pc_hd_filtered(p,t.size);}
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

fn source_texture_has_alpha_test(b: u32) -> bool {
    let flags=setups[b];
    return ((flags&F_ATE)!=0u && (setups[b+7u]&7u)>1u) ||
           (flags&(F_PABE|F_ABE))==(F_PABE|F_ABE);
}

fn pc_hd_sample(b: u32, uv: vec2<f32>, linear: bool,world_bounds: vec4f,exact: bool) -> vec4<f32> {
    let t = pc_hd_texture(b);
    let p = (uv - vec2<f32>(t.origin)) * vec2<f32>(t.scale);
    if (!linear || (t.format&256u)!=0u) {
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
    return pc_round_sample(pc_hd_linear(t,p,!exact && pc_hd_direct(t)));
}

fn pc_hd_material(b: u32, uv: vec2<f32>, dx: vec2<f32>, dy: vec2<f32>, exact: bool) -> vec4<f32> {
    let t = pc_hd_texture(b);
    let scale = vec2<f32>(t.scale);
    let p = (uv - vec2<f32>(t.origin)) * scale;
    let direct=!exact && pc_hd_direct(t);
    let footprint = pc_material_footprint(dx * scale, dy * scale);
    if (footprint.count == 1u) { return pc_round_sample(pc_hd_linear(t,p,direct)); }
    var sum = vec4<f32>(0.0);
    for (var i = 0u; i < footprint.count; i++) {
        sum += pc_hd_linear(t,p+pc_material_offset(footprint,i),direct);
    }
    return pc_round_sample(sum / f32(footprint.count));
}
// END HD SAMPLING

fn decoded_tap(xy: vec2i,mip: u32,extent: vec2i) -> vec4f {
    let p=clamp(xy,vec2i(0),extent-vec2i(1));
    return round(textureLoad(decoded_tex,p,i32(mip))*255.0);
}
fn native_decoded_tap(level: u32, xy: vec2i) -> vec4f {
    let mip=min(level,textureNumLevels(decoded_tex)-1u);
    return decoded_tap(xy,mip,vec2i(textureDimensions(decoded_tex,mip)));
}
fn native_decoded_linear(level: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u,exact: bool) -> vec4f {
    let mip=min(level,textureNumLevels(decoded_tex)-1u);
    let extent=vec2i(textureDimensions(decoded_tex,mip));
    let region=mode==vec2u(2);
    let valid_region=all(select(vec2<bool>(true),select(vec2<bool>(false),mx<vec2u(size),mn<=mx),region));
    if(!exact && all(mode<vec2u(3)) && valid_region && all(extent==size)) {
        // A region-clamp axis can use one filtered fetch once both neighbors
        // are guaranteed to remain inside its authored texel-center range.
        let position=clamp(uv,select(vec2f(-1e30),vec2f(mn)+0.5,region),
            select(vec2f(1e30),vec2f(mx)+0.5,region));
        return textureSampleLevel(decoded_tex,decoded_sampler,position/vec2f(size),f32(mip))*255.0;
    }
    let center=uv-vec2f(0.5);
    let cell=vec2i(floor(center));
    let f=center-vec2f(cell);
    let xa=wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x);
    let xb=wrap_coord(cell.x+1,size.x,mode.x,mn.x,mx.x);
    let ya=wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y);
    let yb=wrap_coord(cell.y+1,size.y,mode.y,mn.y,mx.y);
    let a=decoded_tap(vec2i(xa,ya),mip,extent);
    let c=decoded_tap(vec2i(xa,yb),mip,extent);
    let top=a+(decoded_tap(vec2i(xb,ya),mip,extent)-a)*f.x;
    let bottom=c+(decoded_tap(vec2i(xb,yb),mip,extent)-c)*f.x;
    return top+(bottom-top)*f.y;
}

// For an interior level-zero footprint, a component gather returns the same
// four UNORM texels as the exact GS filter. A rejected zero-weight FB_ONLY
// sample has no color or depth effect, so its RGB texels need never be read.
fn gather_linear(taps: vec4f,f: vec2f) -> f32 {
    let t=round(taps*255.0);
    let top=t.w+(t.z-t.w)*f.x;
    let bottom=t.x+(t.y-t.x)*f.x;
    return top+(bottom-top)*f.y;
}
fn covered_linear(uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u) -> vec4f {
    let center=uv-0.5;
    let cell=vec2i(floor(center));
    let extent=vec2i(textureDimensions(decoded_tex));
    let region=mode==vec2u(2u);
    if (any(mode==vec2u(3u)) || any(cell<vec2i(0)) || any(cell>=min(size,extent)-1) ||
        any(region & ((cell<vec2i(mn)) | (cell>=vec2i(mx))))) {
        return native_decoded_linear(0u,uv,size,mode,mn,mx,true);
    }
    // Sample exactly between the four texel centers so the gather never
    // depends on subpixel filtering precision or the sampler's address mode.
    let position=vec2f(cell+1)/vec2f(extent);
    let f=center-vec2f(cell);
    let alpha=gather_linear(textureGather(3,decoded_tex,decoded_sampler,position),f);
    if (alpha+0.5<1.0) { discard; }
    let r=gather_linear(textureGather(0,decoded_tex,decoded_sampler,position),f);
    let g=gather_linear(textureGather(1,decoded_tex,decoded_sampler,position),f);
    let b=gather_linear(textureGather(2,decoded_tex,decoded_sampler,position),f);
    return vec4f(r,g,b,alpha);
}

// Some native sprite charts address original GS cells or restrict taps to
// an atlas rectangle. The regular shader and its CT24 specialization use the
// same address calculation before reading the decoded texture.
fn decoded_point_cell(b: u32, source: u32, pos: vec2f, uv: vec2f, size: vec2i,
                 mode: vec2u, mn: vec2u, mx: vec2u, world_bounds: vec4f) -> vec2i {
    var xy=vec2i(floor(uv));
    if ((source&64u)!=0u) { xy=indexed_composite_cell(pos,b); }
    if ((source&4u)!=0u) {
        let bounds=vec2u(setups[b+42u],setups[b+43u]);
        let low=select(vec2i(bounds&vec2u(65535u)),vec2i(world_bounds.xy),(source&262144u)!=0u);
        let high=select(vec2i(bounds>>vec2u(16u)),vec2i(world_bounds.zw),(source&262144u)!=0u);
        xy=clamp(xy,low,high);
    }
    return vec2i(wrap_coord(xy.x,size.x,mode.x,mn.x,mx.x),
                 wrap_coord(xy.y,size.y,mode.y,mn.y,mx.y));
}
fn decoded_point(b: u32, source: u32, pos: vec2f, uv: vec2f, size: vec2i,
                 mode: vec2u, mn: vec2u, mx: vec2u, world_bounds: vec4f) -> vec4f {
    return native_decoded_tap(0u,decoded_point_cell(b,source,pos,uv,size,mode,mn,mx,world_bounds));
}

struct NativeMip {
    level: u32,
    fraction: f32,
    linear: bool,
}
fn native_mip_pick(b: u32,q: f32,linear: bool) -> NativeMip {
    let mip=setups[b+52u];
    if(mip==0u) { return NativeMip(0u,0.0,linear); }
    let bias=f32(bitcast<i32>(((mip>>16u)&4095u)<<20u)>>20u)/16.0;
    var lod=bias;
    if((mip&1u)==0u) {
        let effective_q=select(q,1.0,q==0.0);
        lod=log2(1.0/max(abs(effective_q),1e-30))*f32(1u<<((mip>>8u)&3u))+bias;
    }
    let highest=min((mip>>1u)&7u,6u);
    let minification=(mip>>5u)&7u;
    if(!(lod>0.0)) { return NativeMip(0u,0.0,((mip>>4u)&1u)!=0u); }
    if(minification<2u) { return NativeMip(0u,0.0,(minification&1u)!=0u); }
    if(highest==0u) { return NativeMip(0u,0.0,minification>=4u); }
    if((minification&1u)==0u) { return NativeMip(u32(min(floor(lod+0.5),f32(highest))),0.0,minification>=4u); }
    let whole=floor(lod);
    if(whole>=f32(highest)) { return NativeMip(highest,0.0,minification>=4u); }
    return NativeMip(u32(whole),lod-whole,minification>=4u);
}
fn native_mip_sample(level: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u,linear: bool,fixed_uv: bool,exact: bool) -> vec4f {
    let extent=max(size>>vec2u(level),vec2i(1));
    let lo=mn>>vec2u(level);
    let hi=mx>>vec2u(level);
    // STQ remains normalized after an axis has reached one texel. FST
    // coordinates retain their explicit level divisor on both axes.
    let p=select(uv*vec2f(extent)/vec2f(size),uv/f32(1u<<level),fixed_uv);
    if(linear) { return pc_round_sample(native_decoded_linear(level,p,extent,mode,lo,hi,exact)); }
    let cell=vec2i(floor(p));
    return native_decoded_tap(level,vec2i(wrap_coord(cell.x,extent.x,mode.x,lo.x,hi.x),wrap_coord(cell.y,extent.y,mode.y,lo.y,hi.y)));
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

// The integer origin is transported separately from interpolated deltas. No
// float conversion of the 32-bit origin is permitted before the comparison.
fn source_depth(in: VOut) -> u32 {
    let setup=setup_base(in.si);
    let sampled_qmap=in.world_depth_origin_plus_one!=0u;
    let origin=select(setups[setup+48u],in.world_depth_origin_plus_one-1u,sampled_qmap);
    var z=origin;
    if (setups[setup+49u]!=0u || sampled_qmap) {
        let step=floor(in.depth_delta);
        if (step>=0.0) {
            if (step>=4294967296.0) { z=0xffffffffu; }
            else {
                let delta=u32(step);
                z=select(origin+delta,0xffffffffu,delta>0xffffffffu-origin);
            }
        } else {
            if (-step>=4294967296.0) { z=0u; }
            else { z=origin-min(origin,u32(-step)); }
        }
    }
    return min(z,setups[setup+23u]);
}

fn destination_sample(in: VOut, local: bool, attachment: vec4f) -> vec4f {
    if (local) { return attachment; }
    return textureLoad(dst_tex,vec2i(in.pos.xy),0);
}

fn native_rgb_operand(selector: u32, source: vec3i, destination: vec3i) -> vec3i {
    if (selector==0u) { return source; }
    if (selector==1u) { return destination; }
    return vec3i(0);
}

fn native_pack16(value: vec4u) -> u32 {
    return (value.r>>3u) | ((value.g>>3u)<<5u) | ((value.b>>3u)<<10u) | ((value.a>>7u)<<15u);
}

fn native_dither(in: VOut,b: u32) -> i32 {
    let physical=vec2f(textureDimensions(dst_tex));
    var logical=in.pos.xy*view.xy/physical;
    if (setups[b+50u]!=0u) {
        let xs=scene_x_scale(setups[b+50u]);
        logical.x=(logical.x-view.x*(0.5*(1.0-xs)))/xs;
    }
    let cell=vec2i(floor(logical))&vec2i(3);
    let index=u32(cell.y*4+cell.x);
    // Native intake packs the exact sixteen signed DIMX cells beside the
    // low-byte AREF/FIX values, preserving the original 40-word source ABI.
    let packed=setups[b+8u+(index>>3u)];
    let value=(packed>>(8u+3u*(index&7u)))&7u;
    return bitcast<i32>(value<<29u)>>29u;
}

fn native_frame_merge(value: vec4u, previous: vec4u, mask: u32, format: u32) -> vec4u {
    if (format==2u || format==10u) {
        let masks=vec4u(mask&255u,(mask>>8u)&255u,(mask>>16u)&255u,mask>>24u);
        let packed_mask=native_pack16(masks);
        let packed=(native_pack16(value)&~packed_mask)|(native_pack16(previous)&packed_mask);
        return vec4u((packed&31u)<<3u,((packed>>5u)&31u)<<3u,((packed>>10u)&31u)<<3u,((packed>>15u)&1u)<<7u);
    }
    let effective=mask|select(0u,0xff000000u,format==1u);
    let lanes=vec4u(effective&255u,(effective>>8u)&255u,(effective>>16u)&255u,effective>>24u);
    return (value&~lanes)|(previous&lanes);
}

// A rendered texture is a normal native image with an explicit chart. Its
// point/bilinear addressing is independent of the destination projection.
fn native_surface_pixel(tex: Tex,b: u32,pixel: vec2i) -> vec4f {
    let value=vec4u(round(textureLoad(src_tex,pixel,0)*255.0));
    let format=setups[b+47u]&15u;
    var raw=value.r|(value.g<<8u)|(value.b<<16u)|(value.a<<24u);
    if (format==2u || format==10u) { raw=native_pack16(value); }
    return unpack(convert(tex,raw));
}

fn native_surface_tap(tex: Tex, b: u32, uv: vec2f) -> vec4f {
    let dimensions=vec2i(textureDimensions(src_tex));
    let logical=vec2f(f32(setups[b+44u]),f32(setups[b+45u]));
    if(any(uv<vec2f(0.0)) || any(uv>=logical)) {
        return native_decoded_tap(0u,vec2i(floor(uv)));
    }
    var position=uv/logical;
    if (setups[b+46u]!=0u) {
        let xs=scene_x_scale(setups[b+46u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    let pixel=clamp(vec2i(floor(position*vec2f(dimensions))),vec2i(0),dimensions-vec2i(1));
    return native_surface_pixel(tex,b,pixel);
}

fn native_surface_wrapped_tap(tex: Tex,b: u32,pixel: vec2i,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u) -> vec4f {
    let dimensions=vec2f(textureDimensions(src_tex));
    let logical=vec2f(f32(setups[b+44u]),f32(setups[b+45u]));
    var normalized=(vec2f(pixel)+vec2f(0.5))/dimensions;
    if(setups[b+46u]!=0u) {
        let xs=scene_x_scale(setups[b+46u]);
        normalized.x=(normalized.x-0.5*(1.0-xs))/xs;
    }
    let uv=normalized*logical;
    let cell=vec2i(floor(uv));
    let addressed=vec2i(wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x),wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y));
    return native_surface_tap(tex,b,vec2f(addressed)+fract(uv));
}
fn native_surface_filter_center(b: u32, uv: vec2f) -> vec2f {
    let logical=vec2f(f32(setups[b+44u]),f32(setups[b+45u]));
    var position=uv/logical;
    if(setups[b+46u]!=0u) {
        let xs=scene_x_scale(setups[b+46u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    return position*vec2f(textureDimensions(src_tex))-vec2f(0.5);
}
fn native_surface_sample(tex: Tex,b: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u,linear: bool) -> vec4f {
    // Interior FST sprites have a bounded chart at level zero. Every
    // bilinear tap already names a physical texel in the captured surface.
    let interior=(setups[b+41u]&2097152u)!=0u && setups[b+52u]==0u;
    if(!linear) {
        if(interior && all(uv>=vec2f(0.0)) && all(uv<vec2f(size))) {
            return native_surface_tap(tex,b,uv);
        }
        let cell=vec2i(floor(uv));
        let addressed=vec2i(wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x),wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y));
        return native_surface_tap(tex,b,vec2f(addressed)+fract(uv));
    }
    let center=native_surface_filter_center(b,uv);
    let cell=vec2i(floor(center));
    let f=center-vec2f(cell);
    if(interior) {
        let last=vec2i(textureDimensions(src_tex))-1;
        let lo=clamp(cell,vec2i(0),last);
        let hi=clamp(cell+1,vec2i(0),last);
        let a=native_surface_pixel(tex,b,lo);
        let c=native_surface_pixel(tex,b,vec2i(lo.x,hi.y));
        let top=a+(native_surface_pixel(tex,b,vec2i(hi.x,lo.y))-a)*f.x;
        let bottom=c+(native_surface_pixel(tex,b,hi)-c)*f.x;
        return pc_round_sample(top+(bottom-top)*f.y);
    }
    let a=native_surface_wrapped_tap(tex,b,cell,size,mode,mn,mx);
    let c=native_surface_wrapped_tap(tex,b,cell+vec2i(0,1),size,mode,mn,mx);
    let top=a+(native_surface_wrapped_tap(tex,b,cell+vec2i(1,0),size,mode,mn,mx)-a)*f.x;
    let bottom=c+(native_surface_wrapped_tap(tex,b,cell+vec2i(1,1),size,mode,mn,mx)-c)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

fn captured_band_rgb(tex: Tex,rgb: vec3u) -> vec4f {
    return unpack(convert(tex,rgb.x|(rgb.y<<8u)|(rgb.z<<16u)));
}

fn captured_band_tap(tex: Tex,pixel: vec2i,first: vec2i,last: vec2i) -> vec4f {
    let rgb=vec3u(round(textureLoad(src_tex,clamp(pixel,first,last),0).rgb*255.0));
    return captured_band_rgb(tex,rgb);
}

// Band records use a half-texel phase to select the original logical
// sample. Recover the source cell edge chart before mapping it onto native
// pixel centers. Clamp the physical footprint to this band's authored rows.
fn captured_backdrop_band(tex: Tex,b: u32,uv: vec2f,linear: bool) -> vec4f {
    let width=640.0;
    let height=448.0;
    let top=f32(setups[b+44u]);
    let padding=f32(setups[b+45u]);
    let xy=uv+vec2f(-padding,top)-vec2f(0.5);
    let extent=vec2f(textureDimensions(src_tex));
    let xs=scene_x_scale(setups[b+46u]);
    let offset=0.5*(1.0-xs);
    let left=offset*extent.x;
    let right=(offset+xs)*extent.x;
    let yscale=extent.y/height;
    let first=vec2i(floor(vec2f(left,top*yscale)));
    let last=min(vec2i(ceil(vec2f(right,(top+32.0)*yscale)))-vec2i(1),vec2i(extent)-vec2i(1));
    let position=vec2f((xy.x/width*xs+offset)*extent.x,xy.y*yscale);
    if (xy.x<0.0 || xy.x>=width) {
        let scale=f32(setups[b+47u]);
        let right_edge=xy.x>=width;
        let edge=select(0.0,width-1.0,right_edge)+0.5/scale;
        let row=(floor(xy.y)+0.5/scale)*yscale;
        let pixel=vec2i(vec2f((edge/width*xs+offset)*extent.x,row));
        let sample=vec3u(round(textureLoad(src_tex,clamp(pixel,first,last),0).rgb*255.0));
        let distance=select(-1.0-floor(xy.x),floor(xy.x)-width,right_edge);
        let fade=select(0u,u32(clamp(distance,0.0,96.0)),padding!=0.0);
        let rgb=(sample*(96u-fade)+vec3u(12u,16u,26u)*fade)/96u;
        return captured_band_rgb(tex,rgb);
    }
    if (!linear) {
        return captured_band_tap(tex,vec2i(floor(position)),first,last);
    }
    let center=position-vec2f(0.5);
    let cell=vec2i(floor(center));
    let frac=fract(center);
    let a=captured_band_tap(tex,cell,first,last);
    let c=captured_band_tap(tex,cell+vec2i(0,1),first,last);
    let upper=mix(a,captured_band_tap(tex,cell+vec2i(1,0),first,last),frac.x);
    let lower=mix(c,captured_band_tap(tex,cell+vec2i(1,1),first,last),frac.x);
    return pc_round_sample(mix(upper,lower,frac.y));
}

// Built-in textures with a single sampled level and no anisotropic footprint
// use the same GS address chart, tap precision, modulation and fog below.
override stock_level_zero: bool = false;
override captured_band_only: bool = false;
fn source_rgba(in: VOut, b: u32, dsx: vec3f, dsy: vec3f, field: bool, covered: bool) -> vec4i {
    let flags = setups[b];
    let modes = setups[b + 7u];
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
        let source_flags = select(setups[b + 41u], 0u, field);
        let source = source_flags & select(0xffffffffu,~(4194304u|4096u|8u|16u),stock_level_zero);
        let replacement = !stock_level_zero && !field && raster.pc_scene_rgba8!=0u;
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
        let material = !stock_level_zero && !field && (in.si & MATERIAL_AF) != 0u && (source & ~1048576u) == 0u && linear &&
                       (flags & F_ZTE) != 0u && ((modes >> 8u) & 2u) != 0u && (replacement || direct_color);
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
        // A conditional alpha gate is discrete: texture interpolation must
        // not cross AREF just because a native UNORM sampler rounds differently.
        // Leave proven all-pass/all-fail PC draws and RGB-only textures on
        // hardware filtering; retain exact taps for the actual coverage gate.
        let exact_texel_filter=field || (source_texture_has_alpha_test(b) &&
            (!(raster.pc_material!=0u) || ((raster.pc_coverage!=0u || (raster.pc_exact_texel_filter!=0u)) && (flags&F_TCC)!=0u)));
        let mip=native_mip_pick(b,select(in.st.z,1.0,(flags&F_FST)!=0u),linear);
        if (captured_band_only) {
            t=captured_backdrop_band(tex,b,in.st.xy/16.0,linear);
        } else if ((source & 4194304u) != 0u) {
            t=captured_backdrop_band(tex,b,vec2f(u,vv),mip.linear);
        } else if (!stock_level_zero && !replacement && setups[b+52u]!=0u && (mip.level!=0u || mip.fraction!=0.0 || (source&4096u)==0u)) {
            let uv=vec2f(u,vv);
            let size=vec2i(sw,sh);
            let mode=vec2u(mu,mv);
            let mn=vec2u(minu,minv);
            let mx=vec2u(maxu,maxv);
            t=native_mip_sample(mip.level,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u,exact_texel_filter);
            if(mip.fraction>0.0) {
                let next=native_mip_sample(mip.level+1u,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u,exact_texel_filter);
                t=pc_round_sample(t+(next-t)*mip.fraction);
            }
        } else if ((source & 4096u) != 0u) {
            t=native_surface_sample(tex,b,vec2f(u,vv),vec2i(sw,sh),vec2u(mu,mv),vec2u(minu,minv),vec2u(maxu,maxv),mip.linear);
        } else if ((source & 8u) != 0u) {
            // CPU admission proves point UVs with only an exact translation.
            // The snapshot has the exact target extent: keep its native sample,
            // rather than quantizing through a logical GS texel coordinate.
            let shift = vec2<i32>(bitcast<i32>(setups[b+44u]), bitcast<i32>(setups[b+45u]));
            let p = vec2<i32>(in.pos.xy) + shift;
            let c00 = unpack(convert(tex, target_raw(p.x,p.y)));
            if ((flags & F_BILINEAR) == 0u) {
                t = c00;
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
                t = pc_round_sample(native_decoded_linear(0u,uv,size,mode,mn,mx,true));
            }
        } else if (replacement) {
            let format=setups[b+59u];
            if (material && (format&256u)==0u) {
                t = pc_hd_material(b, vec2<f32>(u,vv), dx, dy, exact_texel_filter);
            } else {
                t = pc_hd_sample(b,vec2<f32>(u,vv),linear,in.world_uv_bounds,exact_texel_filter);
            }
        } else if ((flags & F_BILINEAR) == 0u) {
            t=decoded_point(b,source,in.pos.xy,vec2f(u,vv),vec2i(sw,sh),vec2u(mu,mv),
                vec2u(minu,minv),vec2u(maxu,maxv),in.world_uv_bounds);
        } else {
            let uv = vec2<f32>(u, vv);
            let size = vec2<i32>(sw, sh);
            let mode = vec2<u32>(mu, mv);
            let mn = vec2<u32>(minu, minv);
            let mx = vec2<u32>(maxu, maxv);
            var footprint = Footprint(1u, vec2<f32>(0.0));
            if (material) { footprint = pc_material_footprint(dx, dy); }
            if (covered && stock_level_zero && exact_texel_filter && textureNumLevels(decoded_tex)==1u &&
                (flags&(F_TCC|F_ATE))==(F_TCC|F_ATE) && (modes&0x330007u)==5u && (setups[b+8u]&255u)>0u && raster.pc_premultiply==1u) {
                // MODULATE/TCC maps zero texture alpha to zero source weight.
                // GEQUAL with a positive AREF rejects it and retains both Z views.
                t = pc_round_sample(covered_linear(uv,size,mode,mn,mx));
            } else if (footprint.count == 1u) {
                t = pc_round_sample(native_decoded_linear(0u, uv, size, mode, mn, mx,exact_texel_filter));
            } else {
                var sum = vec4<f32>(0.0);
                for (var i = 0u; i < footprint.count; i++) {
                    sum += native_decoded_linear(0u, uv + pc_material_offset(footprint, i), size, mode, mn, mx,exact_texel_filter);
                }
                t = pc_round_sample(sum / f32(footprint.count));
            }
        }
        let tr = i32(t.x);
        let tg = i32(t.y);
        let tb = i32(t.z);
        let ta = i32(t.w);
        let tcc = (flags & F_TCC) != 0u;
        switch select((modes >> 20u) & 3u, 0u, field) {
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
    return vec4i(r,g,bl,a);
}

fn shade_source(in: VOut, b: u32, dsx: vec3f, dsy: vec3f) -> vec4i {
    return source_rgba(in,b,dsx,dsy,false,false);
}

fn discrete_fragment(raw: VOut) -> VOut {
    var result=raw;
    if(raw.line_info.x==0.0) {return result;}
    let scale=raw.line_info.w;
    let pixel=vec2u(raw.pos.xy);
    let pixels=vec2u(u32(raw.line_info.z),u32(view.z));
    let size=vec2u(view.xy);
    let owned=((pixel*2u+vec2u(1u))*size)/(pixels*2u);
    let center=view.x*0.5;
    // The source cell writer truncates Hor+ edges before mapping them to
    // native sample centers. Invert that same ownership chart, including
    // cells collapsed by the authored aperture.
    let cell=vec2f(ceil((f32(owned.x+1u)-center)/scale+center)-1.0,f32(owned.y));
    let b=setup_base(raw.si);
    let clip=vec4u(setups[b+10u]&65535u,setups[b+11u]&65535u,setups[b+10u]>>16u,setups[b+11u]>>16u);
    result.line_info.x=-1.0;
    let start=raw.line_xy.xy;let delta=raw.line_xy.zw-start;
    let steps=raw.line_info.x-1.0;
    let count=max(1.0,steps);
    let axis=select(1u,0u,abs(delta.x)>=abs(delta.y));
    var estimate=0.0;
    if(steps>0.0) {estimate=(cell[axis]-start[axis])*steps/delta[axis];}
    let first=i32(floor(estimate))-1;
    for(var candidate=0;candidate<4;candidate++) {
        let k=first+candidate;
        if(k<0 || f32(k)>=count) {continue;}
        var t=0.0;
        if(steps>0.0) {t=f32(k)/steps;}
        let p=start+delta*t;
        let rounded=sign(p)*floor(abs(p)+vec2f(0.5));
        if(any(rounded<vec2f(clip.xy)) || any(rounded>vec2f(clip.zw))) {continue;}
        let lx=fma(rounded.x-center,scale,center);
        let rx=fma(rounded.x+1.0-center,scale,center);
        let lo=vec2u(clamp(vec2f(lx,rounded.y),vec2f(0.0),view.xy));
        let hi=vec2u(clamp(vec2f(rx,rounded.y+1.0),vec2f(0.0),view.xy));
        let first_pixel=(2u*lo*pixels+size-vec2u(1u))/(2u*size);
        let last_pixel=(2u*hi*pixels+size-vec2u(1u))/(2u*size);
        if(any(pixel<first_pixel) || any(pixel>=last_pixel)) {continue;}
        result.line_info.x=raw.line_info.x;
        result.col=trunc(raw.line_color0+(raw.line_color1-raw.line_color0)*t);
        result.st=raw.line_st0.xyz*(1.0-t)+raw.line_st1.xyz*t;
        result.fog=trunc(raw.line_st0.w+(raw.line_st1.w-raw.line_st0.w)*t);
        result.depth_delta=floor(raw.line_info.y*t);
        return result;
    }
    return result;
}

fn native_shaded(in: VOut,b: u32,rgba: vec4i,previous: vec4u,keep_alpha: bool,keep_depth: bool) -> Shaded {
    let flags=setups[b];
    let modes=setups[b+7u];
    let native_color=setups[b+51u];
    let native_color_mode=native_color&7u;
    let native_alpha_fail_depth=(native_color&8u)!=0u;
    let r=rgba.r; let g=rgba.g; let bl=rgba.b; let a=rgba.a;
    var s: Shaded;
    s.keep_depth=keep_depth;
    s.factor=f32(min(a,128))/128.0;
    let dst=vec3i(previous.rgb);
    let src=vec3i(r,g,bl);
    var rgb=src;
    if (native_color_mode==3u || native_color_mode==4u) {
        let c=select(a,i32(setups[b+9u]&255u),((modes>>16u)&3u)==2u);
        // Arithmetic right shift of the negative GS term is floor;
        // reverse subtract therefore needs ceil of its positive magnitude.
        let bias=select(0,127,native_color_mode==4u);
        rgb=(src*c+vec3i(bias))>>vec3u(7u);
    } else if (raster.bmode==5u && native_color_mode!=2u && (flags&F_ABE)!=0u &&
               ((flags&F_PABE)==0u || (a&128)!=0)) {
        let source_a=native_rgb_operand((modes>>12u)&3u,src,dst);
        let source_b=native_rgb_operand((modes>>14u)&3u,src,dst);
        let source_d=native_rgb_operand((modes>>18u)&3u,src,dst);
        let factor=(modes>>16u)&3u;
        var c=i32(setups[b+9u]&255u);
        if (factor==0u) { c=a; }
        if (factor==1u) { c=select(i32(previous.a),128,(setups[b+3u]&15u)==1u); }
        rgb=(((source_a-source_b)*c)>>vec3u(7u))+source_d;
    }
    let frame_format=setups[b+3u]&15u;
    if (raster.bmode==5u && (flags&F_DTHE)!=0u && (frame_format==2u || frame_format==10u)) {
        rgb+=vec3i(native_dither(in,b));
    }
    if ((flags&F_COLCLAMP)!=0u) { rgb=clamp(rgb,vec3i(0),vec3i(255)); }
    else { rgb=rgb&vec3i(255); }
    let alpha=u32(a&255)|select(0u,128u,(flags&F_FBA)!=0u);
    var output=vec4u(vec3u(rgb),alpha);
    if (raster.bmode==5u) {
        let mask=setups[b+4u]|select(0u,0xff000000u,keep_alpha);
        output=native_frame_merge(output,previous,mask,frame_format);
    }
    s.rgb=vec3f(output.rgb)/255.0;
    s.alpha=select(f32(output.a)/255.0,1.0,native_alpha_fail_depth && native_color_mode==1u);
    s.awrite=1.0;
    return s;
}

fn shade_screen(in: VOut, local: bool, attachment: vec4f) -> Shaded {
    // Keep derivatives before all setup-dependent branches and discards.
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    if(in.line_info.x<0.0) {discard;}
    let b=setup_base(in.si);
    let flags=setups[b];
    let modes=setups[b+7u];
    // 0: exact ordered destination read; 1: destination-independent
    // integer output; 2: unit attachment blend; 3/4: integer source product
    // for attachment add/reverse subtract. Z remains independent.
    let native_color=setups[b+51u];
    let native_color_mode=native_color&7u;
    let native_alpha_fail_depth=(native_color&8u)!=0u;
    var previous=vec4u(0u);
    if (raster.bmode>=5u) {
        if (raster.bmode==5u) {
            if (native_color_mode==0u) { previous=vec4u(round(clamp(destination_sample(in,local,attachment),vec4f(0.0),vec4f(1.0))*255.0)); }
            if ((flags&F_DATE)!=0u && (((previous.a&128u)!=0u)!=((flags&F_DATM)!=0u))) { discard; }
        }
        if (!(raster.hardware_z!=0u) && (flags&F_ZTE)!=0u) {
            let test=(modes>>8u)&3u;
            if (test==0u) { discard; }
            if (test>=2u) {
                let z=source_depth(in);
                let old=textureLoad(dst_depth,vec2i(in.pos.xy),0).r & setups[b+23u];
                if ((test==2u && z<old) || (test==3u && z<=old)) { discard; }
            }
        }
    }
    let scan_mask=(modes>>28u)&3u;
    if (scan_mask>=2u) {
        let row=((2u*u32(in.pos.y)+1u)*u32(view.y))/(2u*u32(view.z));
        if ((row&1u)==(scan_mask&1u)) { discard; }
    }
    let rgba=shade_source(in,b,dsx,dsy);
    let r=rgba.r; let g=rgba.g; let bl=rgba.b; let a=rgba.a;
    // Test the shaded alpha, AFTER texture function and BEFORE FBA writes
    // its forced bit. For split AFAIL draws, only the colour passes use
    // this gate; the depth pass must also see samples from the plain gate.
    if (!(raster.depth_only!=0u) && ((raster.pabe_pass == 1u && (a & 128) == 0) ||
                        (raster.pabe_pass == 2u && (a & 128) != 0))) { discard; }
    var keep_alpha = false;
    var keep_depth = false;
    if ((flags & F_ATE) != 0u) {
        let av = u32(a);
        let aref = setups[b + 8u]&255u;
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
            if ((raster.fused_afail!=0u) && fail == 2u) {
                // Return the raw previous RGBA8; do not re-pack it under
                // the current frame format, apply FBMSK, blend, dither or FBA.
                return Shaded(vec3f(previous.rgb)/255.0,f32(previous.a)/255.0,0.0,1.0,false);
            } else if (native_alpha_fail_depth) {
                // Both outcomes write Z. Zero is neutral for additive and
                // reverse-subtract blending; zero alpha also keeps RGB
                // when the material normally replaces the attachment.
                return Shaded(vec3f(0.0),0.0,0.0,1.0,false);
            } else if ((raster.fused_afail!=0u) && (fail == 1u || fail == 3u)) {
                keep_depth = true;
            } else if ((raster.depth_only!=0u)) {
                if (fail != 2u) {
                    discard;
                }
            } else if ((raster.alpha_only!=0u)) {
                if (fail != 1u) {
                    discard;
                }
            } else if (fail == 0u || (fail == 2u && (modes & 7u) != 0u)) {  // (a test that never passes with "depth only on failure" is one draw with the colour mask off: classify() in hwdraw.cpp, the depth must be written)
                discard;
            }
        }
    }
    var s: Shaded;
    s.keep_depth = keep_depth;
    var levels = vec3<f32>(f32(r & 255), f32(g & 255), f32(bl & 255));
    s.factor = f32(min(a, 128)) / 128.0;
    if (raster.bmode >= 5u) {
        return native_shaded(in,b,rgba,previous,keep_alpha,keep_depth);
    } else if (raster.bmode == 4u) {
        let dst = vec3<i32>(round(destination_sample(in,local,attachment).rgb * 255.0));
        let src = vec3<i32>(r, g, bl);
        // As is the shaded GS value, not the clamped Vulkan blend factor.
        // Shift the signed difference before clamping the final RGB.
        levels = vec3<f32>(clamp(dst + (((src - dst) * a) >> vec3<u32>(7u)), vec3<i32>(0), vec3<i32>(255)));
    } else if (raster.bmode != 0u) {
        let cf = select(a, i32(setups[b + 9u]&255u), raster.bfac == 1u);  // the chip's factor, 0x80 = 1.0
        if (raster.bmode >= 2u) {
            // The forms Cs * C added to or taken from the target: the product is computed here as the chip does ((Cs * C) >> 7, taken from below or above) and the card only
            // adds it (its factors are one), so nothing is rounded by the card. A product over 255 saturates the same way in the card.
            let m = vec3<i32>(r & 255, g & 255, bl & 255) * cf + vec3<i32>(select(0, 127, raster.bmode == 3u));
            levels = vec3<f32>(min(m >> vec3<u32>(7u), vec3<i32>(255)));
        } else if (cf > 0) {
            // The card's blender takes the colour and the factor in 8 bits and rounds to nearest; the chip cuts down. The blend adds Cs * F (F = n / 255), so moving the colour
            // down by bitcast<f32>(raster.rnd) / F levels (a whole number: the card keeps no fraction of it) moves the result down by about bitcast<f32>(raster.rnd), just under half a step.
            let n = floor(f32(min(cf, 128)) * 255.0 / 128.0 + 0.5);
            let fq = select(n, 255.0 - n, (raster.binv!=0u)) / 255.0;
            if (fq > 0.0) {
                levels = clamp(floor(levels - bitcast<f32>(raster.rnd) / fq + 0.5), vec3<f32>(0.0), vec3<f32>(255.0));
            }
        }
    }
    s.rgb = levels / 255.0;
    s.alpha = select(f32((a & 255) | select(0, 128, (flags & F_FBA) != 0u)) / 255.0,1.0,
        native_alpha_fail_depth); // FBA forces the stored alpha's top bit
    s.awrite = select(1.0, 0.0, keep_alpha);
    return s;
}

fn shade(in: VOut) -> Shaded {
    return shade_screen(in,false,vec4f(0.0));
}

fn color(in: VOut, s: Shaded) -> vec4<f32> {
    // the output alpha: the card's blend factor when the draw blends with the shape's alpha (the chip counts 0x80 as 1.0), else the alpha itself

    var out_a = s.alpha;
    if ((setups[setup_base(in.si) + 40u] & 1u) != 0u && !(raster.alpha_only!=0u)) {
        out_a = s.factor;
    }
    return vec4<f32>(s.rgb, out_a);
}

struct NativeOut {
    @location(0) color: vec4f,
    @location(1) integer_depth: u32,
}

@fragment
fn fs(raw: VOut) -> NativeOut {
    let in=discrete_fragment(raw);
    return NativeOut(color(in,shade(in)),source_depth(in));
}

@fragment
fn fs_color(raw: VOut) -> @location(0) vec4f {
    let in=discrete_fragment(raw);
    return color(in,shade(in));
}

@fragment
fn fs_screen_local(raw: VOut) -> @location(0) vec4f {
    let in=discrete_fragment(raw);
    return color(in,shade_screen(in,true,textureLoad(current_color,vec2i(0))));
}

fn sample_depth(z: u32) -> f32 {
    // Float depth is only the hardware specialization and authored-effect
    // interoperability view. Its 24-bit contract matches native checkpoints
    // and authored-depth reconciliation even when integer Z is Z32.
    return f32(min(z,0xffffffu))/16777216.0;
}

// Every World producer supplies a 24-bit origin plus one. For a finite
// delta, clamping it to +/- 2^24 before the signed add gives exactly the
// same final 24-bit depth as the generic 32-bit saturating source operation.
// Avoid the generic screen-origin selection and overflow branches on every
// PC fragment. The authored depth mask is still applied before normalization.
fn pc_world_depth(in: VOut) -> f32 {
    let delta=i32(clamp(floor(in.depth_delta),-16777216.0,16777216.0));
    let z=u32(max(0,i32(in.world_depth_origin_plus_one)-1+delta));
    return sample_depth(min(z,setups[setup_base(in.si)+23u]));
}

struct DepthOut {
    @location(0) c: vec4<f32>,
    @location(1) integer_depth: u32,
    @builtin(frag_depth) z: f32,
}

struct ColorDepthOut {
    @location(0) c: vec4f,
    @builtin(frag_depth) z: f32,
}

fn pc_coverage(alpha: u32, b: u32) -> bool {
    if ((setups[b]&F_ATE)==0u) { return true; }
    let reference=setups[b+8u]&255u;
    switch (setups[b+7u]&7u) {
        case 0u: { return false; }
        case 1u: { return true; }
        case 2u: { return alpha<reference; }
        case 3u: { return alpha<=reference; }
        case 4u: { return alpha==reference; }
        case 5u: { return alpha>=reference; }
        case 6u: { return alpha>reference; }
        default: { return alpha!=reference; }
    }
}

struct PcSource {
    color: vec4f,
    weight: f32,
}
fn pc_source_blend(source: vec4i,b: u32) -> PcSource {
    let alpha=u32(source.a)&255u;
    let factor=(setups[b+7u]>>16u)&3u;
    var strength=128; // the RGB24 destination has opaque coverage
    if (factor==0u) { strength=source.a; }
    if (factor==2u) { strength=i32(setups[b+9u]&255u); }
    let weight=f32(strength)/128.0;
    var rgb=vec3f(source.rgb)/255.0;
    // Apply the source contribution before RGBA8 clamps fragment outputs.
    // Untextured tint may exceed 255 even with ordinary [0,1] opacity.
    if (raster.pc_premultiply==1u) { rgb*=weight; }
    if (raster.pc_premultiply==2u) { rgb*=1.0-weight; }
    if (raster.pc_premultiply>=3u) {
        // The signed product drops seven fractional bits before addition.
        // Reverse subtraction subtracts its ceiling from the attachment.
        let bias=select(0,127,raster.pc_premultiply==4u);
        rgb=vec3f((source.rgb*strength+vec3i(bias))>>vec3u(7u))/255.0;
    }
    let stored=alpha|select(0u,128u,(setups[b]&F_FBA)!=0u);
    return PcSource(vec4f(rgb,f32(stored)/255.0),weight);
}

fn pc_material_source(in: VOut) -> PcSource {
    let b=setup_base(in.si);
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    if (in.line_info.x<0.0) { discard; }
    let source=shade_source(in,b,dsx,dsy);
    let accepted=pc_coverage(u32(source.a),b);
    if ((raster.pc_coverage==1u && !accepted) || (raster.pc_coverage==2u && accepted)) { discard; }
    if (raster.pc_coverage==3u && !accepted) { return PcSource(vec4f(0.0),0.0); }
    return pc_source_blend(source,b);
}
fn pc_material_color(source: PcSource) -> vec4f {
    var rgba=source.color;
    if ((raster.pc_factor_alpha!=0u)) { rgba.a=source.weight; }
    return rgba;
}

// CT24 FB_ONLY always blends RGB after a successful Z test. The alpha
// comparison selects the depth written to both exact representations.
struct CoveredFieldOut {
    @location(0) raw: u32,
    @location(1) color: vec4f,
    @builtin(frag_depth) depth: f32,
}
// Accepted samples only replace depth with the source Z or a previous Z
// that passed its comparison. Both are bounded by the original raster Z.
@fragment @early_depth_test(less_equal)
fn fs_covered_field(sample: FieldBillboard) -> CoveredFieldOut {
    var in: VOut;
    in.pos=sample.pos;in.col=sample.col;in.st=sample.st;in.fog=sample.fog;in.si=sample.si;
    in.depth_delta=sample.depth_delta;in.world_depth_origin_plus_one=sample.world_depth_origin_plus_one;
    in.world_uv_bounds=sample.world_uv_bounds;
    let b=setup_base(in.si);
    let dx=dpdxFine(in.st);
    let dy=dpdyFine(in.st);
    if (raster.hardware_z!=0u) {
        let previous=textureLoad(current_integer_depth,vec2i(0)).x;
        let old_z=bitcast<f32>(previous);
        let z=pc_world_depth(in);
        let test=(setups[b+7u]>>8u)&3u;
        if (z<old_z || (test==3u && z==old_z)) { discard; }
        let rgb=source_rgba(in,b,dx,dy,false,true);
        let accepted=pc_coverage(u32(rgb.a),b);
        let blended=pc_source_blend(rgb,b);
        if (!accepted && blended.weight==0.0 && raster.pc_premultiply==1u) { discard; }
        return CoveredFieldOut(select(previous,bitcast<u32>(z),accepted),pc_material_color(blended),select(old_z,z,accepted));
    }
    let z=u32(pc_world_depth(in)*16777216.0);
    let strict=((setups[b+7u]>>8u)&3u)==3u;
    var previous=0u;
    if (strict) {
        previous=textureLoad(current_integer_depth,vec2i(0)).x;
        if (z<=previous) { discard; }
    }
    let rgb=source_rgba(in,b,dx,dy,false,true);
    let blended=pc_source_blend(rgb,b);
    let output=pc_material_color(blended);
    // D32 stores the exact Z16 and compares GREATER_EQUAL. On acceptance
    // it tests and writes source Z directly, including equal-depth ties.
    if (pc_coverage(u32(rgb.a),b)) { return CoveredFieldOut(z,output,sample_depth(z)); }
    // FB_ONLY with zero source-over weight preserves all three attachments.
    if (blended.weight==0.0 && raster.pc_premultiply==1u) { discard; }
    if (!strict) {
        previous=textureLoad(current_integer_depth,vec2i(0)).x;
        if (z<previous) { discard; }
    }
    return CoveredFieldOut(previous,output,sample_depth(previous));
}

// Reverse-Z uses GREATER/GREATER_EQUAL. DepthLess permits an early
// rejection against the conservative upper bound, while exact late depth
// and alpha coverage still own writes. Do not force EarlyFragmentTests.
@fragment @early_depth_test(less_equal)
fn fs_pc_material(raw: VOut) -> ColorDepthOut {
    let in=discrete_fragment(raw);
    return ColorDepthOut(pc_material_color(pc_material_source(in)),pc_world_depth(in));
}

@fragment
fn fs_pc_color_only(raw: VOut) -> @location(0) vec4f {
    return pc_material_color(pc_material_source(discrete_fragment(raw)));
}

@fragment
fn fs_color_depth(raw: VOut) -> ColorDepthOut {
    let in=discrete_fragment(raw);
    return ColorDepthOut(color(in,shade(in)),sample_depth(source_depth(in)));
}

@fragment
fn fs_depth(raw: VOut) -> DepthOut {
    let in=discrete_fragment(raw);
    let s = shade(in);
    var z = source_depth(in);
    if ((raster.fused_afail!=0u) && !(raster.hardware_z!=0u) && s.keep_depth) {
        // Re-emit all 32 previous bits, not the mask used for comparison.
        z = textureLoad(dst_depth,vec2i(in.pos.xy),0).r;
    }
    return DepthOut(color(in,s),z,sample_depth(z));
}

// One disjoint segment per *primitive*, allowing its samples to be captured
// with the normal raster coverage/interpolation without fragment ordering or
// atomics. The first half records depth and which planes may change.
// Only samples that contribute RGB have a payload in the second half.
@group(1) @binding(0) var<storage,read> field_meta: array<vec4u>;
@group(1) @binding(1) var<storage,read_write> field_samples: array<u32>;

fn field_address(shape: u32, at: vec2u) -> u32 {
    let r=field_meta[2u+2u*shape];
    let p=at-r.xy;
    if (any(p>=r.zw)) { return 0xffffffffu; }
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}

@fragment
fn fs_field_capture(in: VOut) {
    let at=field_address(in.field_index,vec2u(in.pos.xy));
    if (at!=0xffffffffu) {
        // field_capture_material admits native MODULATE with a conditional alpha test
        // and no source chart. scene_material_af excludes its alpha blend and test.
        let b=setup_base(in.si);
        let c=vec4u(source_rgba(in,b,vec3f(0.0),vec3f(0.0),true,false));
        let alpha=c.a&255u;
        let writes_depth=alpha>=(setups[b+8u]&255u);
        // The cleared sample belongs exclusively to this primitive. A
        // transparent FB_ONLY failure leaves both planes untouched. At
        // AREF=0 it still contributes Z without a color payload.
        if (alpha!=0u || writes_depth) {
            field_samples[at]=source_depth(in)|select(0u,65536u,alpha!=0u)|select(0u,131072u,writes_depth);
            if (alpha!=0u) {
                field_samples[arrayLength(&field_samples)/2u+at]=c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u);
            }
        }
    }
}
