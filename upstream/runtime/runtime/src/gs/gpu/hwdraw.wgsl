// Native PC raster: continuous geometry and exact source texture semantics.
// Depth, alpha tests, blend factors and color masks follow the ordered scene
// commands. Texture inputs are decoded native images, authenticated DDS
// assets, or explicit immutable views of rendered native attachments.

struct VIn {
    @location(0) pos: vec2<f32>,
    @location(1) z: f32,
    @location(2) col: vec4<f32>,
    @location(3) st: vec3<f32>,
    @location(4) fog: f32,
    @location(5) si: u32,
}

struct VOut {
    @invariant @builtin(position) pos: vec4<f32>, // shared raster edges across material/Z pipelines
    @location(0) col: vec4<f32>,
    @location(1) st: vec3<f32>,
    @location(2) fog: f32,
    @location(3) @interpolate(flat) si: u32,
    @location(4) depth_delta: f32,
    @location(5) @interpolate(flat) field_index: u32,
    @location(6) @interpolate(flat) cell_shift: vec2f,
    @location(7) @interpolate(flat) qmap_depth_origin_plus_one: u32,
}

@group(0) @binding(0) var<storage, read> setups: array<u32>;
@group(0) @binding(1) var<storage, read> scene_arena: array<u32>;
@group(0) @binding(2) var<uniform> view: vec4<f32>;  // logical width/height, physical height, motion alpha (source ignores w)
struct MotionView {
    rect: vec4f,
    camera_view: mat4x4f,
    projection: mat4x4f,
}
// Motion vertex entry points read an extended uniform at the same binding.
// The source vertices and all fragment entry points require only its prefix.
@group(0) @binding(2) var<uniform> motion_view: MotionView;
@group(0) @binding(3) var<storage, read> texture_pixels: array<u32>; // immutable decoded native RGBA
@group(0) @binding(4) var<storage, read> texture_levels: array<vec4u>; // offset,width,height,source level
@group(0) @binding(5) var<storage, read> world_geometry: array<u32>; // 20 words per immutable local mesh
@group(0) @binding(6) var src_tex: texture_2d<f32>;  // independent native source image or frozen source snapshot
@group(0) @binding(7) var dst_tex: texture_2d<f32>;  // immutable destination at this primitive's ordered frontier
@group(0) @binding(8) var dst_depth: texture_2d<u32>; // exact integer Z at the same frontier

override ALPHA_ONLY: bool = false;  // the draw that writes only the alpha channel (raw alpha), for shapes that blend with their alpha as the factor
override PABE_PASS: u32 = 0u; // 0 unchanged, 1 alpha bit7 set, 2 clear
override PC_SCENE_RGBA8: bool = false; // on this pipeline binding 1 is the current submit arena
override BMODE: u32 = 0u;  // 0 fixed function, 1 rounding offset, 2/3 products, 4 source-over, 5 native integer composition
override BFAC: u32 = 0u;  // the chip's factor C: 0 the shape's alpha, 1 FIX (setup word 9); both count 0x80 as 1.0 and may be larger
override BINV: bool = false;  // BMODE 1: the card's factor for the colour is one minus the blend factor
override RND: f32 = 0.0;  // BMODE 1: the exact blend rounding offset, in channel levels
override DEPTH_ONLY: bool = false;  // the second draw of a shape whose depth write depends on its alpha test: depth only, discards what failed
override STORAGE_DEPTH: bool = false; // ordered read-only depth for authoritative sprite lists
override FUSED_AFAIL: bool = false; // one native MRT draw, with previous planes at this primitive's frontier
override HARDWARE_Z: bool = false; // use the ordered attachment compare instead of sampling a previous R32Uint snapshot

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
const VERTEX_SETUP_FLAGS: u32 = MATERIAL_AF | TRUNCATE_TEST_ALPHA;
const AF_MAX_TAPS: u32 = 8u;

fn vertex_in_rect(v: VIn, clip_z: f32, size: vec2f) -> VOut {
    var o: VOut;
    let p = v.pos / size;
    o.pos = vec4<f32>(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, clip_z, 1.0);
    o.col = v.col;
    o.st = v.st;
    o.fog = v.fog;
    o.si = v.si;
    o.depth_delta = v.z;
    return o;
}

fn vertex(v: VIn, clip_z: f32) -> VOut { return vertex_in_rect(v,clip_z,view.xy); }

fn world_local(mesh: u32, corner: u32) -> vec4f {
    let p=mesh*20u+corner*4u;
    return bitcast<vec4f>(vec4u(world_geometry[p],world_geometry[p+1u],world_geometry[p+2u],world_geometry[p+3u]));
}

fn world_gs(chart: mat4x4f, point: vec4f) -> vec3f {
    let clip=chart*point;
    return clip.xyz*(1.0/clip.w);
}

fn world_position(gs: vec3f, offset: u32, width: f32, scale: f32) -> vec2f {
    var p=(trunc(gs.xy*16.0)-vec2f(f32(offset&65535u),f32(offset>>16u)))/16.0;
    if (scale!=1.0) { p.x=fma(p.x-width*0.5,scale,width*0.5); }
    return p;
}

fn setup_vec4(i: u32) -> vec4f {
    return bitcast<vec4f>(vec4u(setups[i],setups[i+1u],setups[i+2u],setups[i+3u]));
}

fn source_vertex(v: VIn, vertex_index: u32, instance: u32, vertex_depth: bool) -> VOut {
    if ((instance&0x80000000u)==0u) { return vertex(v,select(0.5,v.z,vertex_depth)); }
    let draw=(instance&0x7fffffffu)>>4u;
    let mesh_corner=setups[draw+1u];
    let mesh=mesh_corner>>2u;
    let corner=(mesh_corner&3u)+vertex_index;
    let chart=mat4x4f(setup_vec4(draw+5u),setup_vec4(draw+9u),setup_vec4(draw+13u),setup_vec4(draw+17u));
    let gs=world_gs(chart,world_local(mesh,corner));
    let setup=(setups[draw]&~VERTEX_SETUP_FLAGS)*STRIDE;
    let mode=setups[setup+50u];
    let scale=select(select(bitcast<f32>(mode),0.75,mode==1u),1.0,mode==0u);
    let uv=world_geometry[mesh*20u+16u+corner];
    let tint=setups[draw+3u];
    var pose: VIn;
    pose.pos=world_position(gs,setups[draw+2u],view.x,scale);
    pose.col=vec4f(vec4u(tint,tint>>8u,tint>>16u,tint>>24u)&vec4u(255u));
    pose.st=vec3f(vec2f(vec2u(uv&65535u,uv>>16u)),1.0);
    pose.fog=f32(setups[draw+4u]);
    pose.si=setups[draw];
    let z=u32(max(gs.z,0.0))&0xffffffu;
    let origin=setups[setup+48u];
    pose.z=f32(i32(z)-i32(origin));
    return vertex(pose,select(0.5,sample_depth(z),vertex_depth));
}

@vertex
fn vs(v: VIn, @builtin(vertex_index) index: u32, @builtin(instance_index) instance: u32) -> VOut {
    return source_vertex(v,index,instance,true);
}

@vertex
fn vs_depth(v: VIn, @builtin(vertex_index) index: u32, @builtin(instance_index) instance: u32) -> VOut {
    return source_vertex(v,index,instance,false);
}

// Paired geometry is immutable. The visual tick changes only view.w; the
// ordinary source shader and all material/depth formulas remain shared.
fn motion_axis(a: f32, b: f32, t: f32) -> f32 {
    if (a==b) { return a; }
    if ((a<=0.0 && b>=0.0) || (a>=0.0 && b<=0.0)) { return (1.0-t)*a+t*b; }
    return a+t*(b-a);
}

fn motion_xy(a: vec2f, b: vec2f) -> vec2f {
    let t=motion_view.rect.w;
    return vec2f(motion_axis(a.x,b.x,t),motion_axis(a.y,b.y,t));
}

fn motion_arena_vec4(i: u32) -> vec4f {
    return bitcast<vec4f>(vec4u(scene_arena[i],scene_arena[i+1u],scene_arena[i+2u],scene_arena[i+3u]));
}

fn motion_qmap_local(geom: u32, corner: u32) -> vec4f {
    let slot=scene_arena[geom+17u];
    if (slot!=0u) { return world_local(slot-1u,corner); }
    return motion_arena_vec4(geom+18u+corner*4u);
}

fn qmap_vertex(v: VIn, endpoint: vec2f, desc: u32, vertex_index: u32, ordinal: u32, vertex_depth: bool) -> VOut {
    let rect=motion_view.rect;
    if (rect.w==0.0) { return vertex_in_rect(v,select(0.5,v.z,vertex_depth),rect.xy); }
    let corner=vertex_index-scene_arena[desc];
    var pose=v;
    var z=scene_arena[desc+4u+corner];
    var z_origin=scene_arena[desc+4u];
    pose.pos=endpoint;
    if (rect.w!=1.0) {
        let geom=scene_arena[desc+1u];
        let anchor=motion_view.camera_view*motion_arena_vec4(geom);
        let basis=mat4x4f(motion_arena_vec4(geom+4u),motion_arena_vec4(geom+8u),motion_arena_vec4(geom+12u),anchor);
        let local=motion_qmap_local(geom,ordinal+corner);
        // The authored basis is camera-local, not world axes. Only the
        // anchor takes the view transform. Keep GS affine FST interpolation
        // by feeding divided/signed positions to the usual raster chart.
        let chart=motion_view.projection*basis;
        let gs=world_gs(chart,local);
        let scale=bitcast<f32>(scene_arena[geom+16u]);
        pose.pos=world_position(gs,scene_arena[desc+2u],rect.x,scale);
        z=u32(clamp(gs.z,0.0,16777215.0));
        z_origin=u32(clamp(world_gs(chart,motion_qmap_local(geom,ordinal)).z,0.0,16777215.0));
    }
    pose.z=f32(i32(z)-i32(z_origin));
    var out=vertex_in_rect(pose,select(0.5,sample_depth(z),vertex_depth),rect.xy);
    out.qmap_depth_origin_plus_one=z_origin+1u;
    return out;
}

fn motion_vertex(v: VIn, endpoint: vec2f, vertex_index: u32, vertex_depth: bool) -> VOut {
    var pose=v;
    pose.pos=motion_xy(v.pos,endpoint);
    let rect=motion_view.rect;
    var shift=vec2f(0.0);
    // Replay bindings use their otherwise unused texture arena for one
    // descriptor per retained draw. Setup and vertex indices are rebased
    // independently after an actor checkpoint.
    let b=1u+8u*((v.si & ~VERTEX_SETUP_FLAGS)-scene_arena[0]);
    let projection=bitcast<f32>(scene_arena[b+7u]);
    if (projection<0.0) { return qmap_vertex(v,endpoint,b,vertex_index,u32(-projection-1.0),vertex_depth); }
    if (projection>0.0) {
        let start_origin=vec2f(bitcast<f32>(scene_arena[b+1u]),bitcast<f32>(scene_arena[b+2u]));
        let end_origin=vec2f(bitcast<f32>(scene_arena[b+3u]),bitcast<f32>(scene_arena[b+4u]));
        let cell_extent=vec2f(bitcast<f32>(scene_arena[b+5u]),bitcast<f32>(scene_arena[b+6u]));
        let corner_index=array<u32,6>(0u,1u,2u,1u,3u,2u)[vertex_index-scene_arena[b]];
        let corner_offset=select(vec2f(0.0),cell_extent,(vec2u(corner_index) & vec2u(1u,2u))!=vec2u(0u));
        let origin=motion_xy(start_origin,end_origin);
        let corner=origin+corner_offset;
        let center=0.5*rect.x;
        pose.pos=vec2f(select(fma(corner.x-center,projection,center),corner.x,projection==1.0),corner.y);
        shift=origin-start_origin;
        // Original projected endpoints are the source-pose oracle. Avoid a
        // second projection rounding at exactly either retained endpoint.
        if (rect.w==0.0) { pose.pos=v.pos; }
        if (rect.w==1.0) { pose.pos=endpoint; }
    }
    var out=vertex_in_rect(pose,select(0.5,v.z,vertex_depth),rect.xy);
    out.cell_shift=shift;
    return out;
}

@vertex
fn vs_motion(v: VIn, @location(6) endpoint: vec2f, @builtin(vertex_index) vertex_index: u32) -> VOut {
    return motion_vertex(v,endpoint,vertex_index,true);
}

@vertex
fn vs_motion_depth(v: VIn, @location(6) endpoint: vec2f, @builtin(vertex_index) vertex_index: u32) -> VOut {
    return motion_vertex(v,endpoint,vertex_index,false);
}

@vertex
fn vs_field(v: VIn, @builtin(vertex_index) index: u32, @builtin(instance_index) shape: u32) -> VOut {
    var o=source_vertex(v,index,shape,false);
    o.field_index=shape&15u;
    return o;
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

fn shifted_axis_cell(n: i32, d: i32, delta: f32) -> i32 {
    // Integer quotient/remainder preserves the exact host sample centre.
    // Subtract the chart shift before flooring, including across zero.
    let q = select(n, n - d + 1, n < 0) / d;
    let base = floor(delta);
    let carry = fma(-(delta - base), f32(d), f32(n - q * d)) < 0.0;
    return q - i32(base) - select(0, 1, carry);
}

fn indexed_composite_cell(pos: vec2<f32>, setup: u32, motion_shift: vec2f) -> vec2<i32> {
    // Recover the integer GS cell at the host sample centre, including the
    // inverse of scene_project_x. Integer arithmetic keeps exact boundaries
    // independent of interpolator rounding, including odd target extents.
    let p = 2 * vec2<i32>(pos) + vec2<i32>(1);
    let width = i32(setups[setup + 46u]);
    let xform = setups[setup + 47u];
    let sampling = setups[setup + 41u];
    let stored_shift = (sampling & 32768u) != 0u;
    let shifted = stored_shift || any(motion_shift!=vec2f(0.0));
    var displacement = motion_shift;
    if (stored_shift) {
        displacement = vec2<f32>(bitcast<f32>(setups[setup + 58u]), bitcast<f32>(setups[setup + 59u]));
    }
    var x: i32;
    let projection = setups[setup + 50u];
    if (projection > 1u) {
        // Custom charts store the projected placement delta, not the
        // historical 16:9 integer phase. 1u still denotes no relocation.
        let placement = select(bitcast<f32>(xform), 0.0, xform == 1u);
        let target_x = f32(p.x-width) * view.x / (2.0 * f32(width)) - placement;
        x = i32(floor(target_x / bitcast<f32>(projection) + 0.5 * view.x - displacement.x));
    } else {
        let wide = (xform & 1u) != 0u;
        let shift = bitcast<i32>(xform) >> 1u;
        let n = select(p.x, 4 * p.x - width, wide) * i32(view.x) - 8 * shift * width;
        let d = select(2, 6, wide) * width;
        x = select(n, n - d + 1, n < 0) / d;
        if (shifted) { x = shifted_axis_cell(n, d, displacement.x); }
    }
    let ny = p.y * i32(view.y);
    let dy = 2 * i32(view.z);
    var y = ny / dy;
    if (shifted) { y = shifted_axis_cell(ny, dy, displacement.y); }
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

// Extend only into the horizontal apron. Retain each
// side's own feedback sample: carry the authored attenuation envelope,
// not an extrapolated UV or the color sampled by the authored quad.
fn feedback_apron_gain(pos: vec2<f32>, b: u32) -> f32 {
    let tail = setups[b + 42u];
    let width = setups[tail + 12u];
    let projection = setups[tail + 13u];
    var u: f32;
    // Zero was previously an unused word in manually built apron records.
    if (projection <= 1u) {
        let x8 = u32(pos.x) * 8u + 4u;
        if (x8 >= width && x8 <= 7u * width) { return 1.0; }
        let edge = width - min(x8, width) + max(x8, 7u * width) - 7u * width;
        u = f32(edge) / f32(width);
    } else {
        let margin = 0.5 * (1.0 - scene_x_scale(projection)) * f32(width);
        let edge = margin - min(pos.x, f32(width) - pos.x);
        if (edge <= 0.0) { return 1.0; }
        u = edge / margin;
    }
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
}

fn pc_hd_rgb565(v: u32) -> vec3<u32> {
    let r = (v >> 11u) & 31u;
    let g = (v >> 5u) & 63u;
    let b = v & 31u;
    return vec3<u32>((r << 3u) | (r >> 2u), (g << 2u) | (g >> 4u), (b << 3u) | (b >> 2u));
}
fn pc_hd_decode(base: u32, width: u32, fmt: u32, x: u32, y: u32) -> u32 {
    if (fmt == 4u || fmt == 5u) {
        let pixel=scene_arena[base+y*width+x];
        if(fmt==5u) { return (pixel&0xff00ff00u)|((pixel&255u)<<16u)|((pixel>>16u)&255u); }
        return pixel;
    }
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

fn native_decoded_tap(level: u32, xy: vec2i) -> vec4f {
    let desc=texture_levels[min(level,7u)];
    let size=vec2i(max(desc.yz,vec2u(1u)));
    let p=vec2u(clamp(xy,vec2i(0),size-vec2i(1)));
    return unpack(texture_pixels[desc.x+p.y*desc.y+p.x]);
}
fn native_decoded_linear(level: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u) -> vec4f {
    let center=uv-vec2f(0.5);
    let cell=vec2i(floor(center));
    let f=center-vec2f(cell);
    let xa=wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x);
    let xb=wrap_coord(cell.x+1,size.x,mode.x,mn.x,mx.x);
    let ya=wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y);
    let yb=wrap_coord(cell.y+1,size.y,mode.y,mn.y,mx.y);
    let a=native_decoded_tap(level,vec2i(xa,ya));
    let c=native_decoded_tap(level,vec2i(xa,yb));
    let top=a+(native_decoded_tap(level,vec2i(xb,ya))-a)*f.x;
    let bottom=c+(native_decoded_tap(level,vec2i(xb,yb))-c)*f.x;
    return top+(bottom-top)*f.y;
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
fn native_mip_sample(level: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u,linear: bool,fixed_uv: bool) -> vec4f {
    let extent=max(size>>vec2u(level),vec2i(1));
    let lo=mn>>vec2u(level);
    let hi=mx>>vec2u(level);
    // STQ remains normalized after an axis has reached one texel. FST
    // coordinates retain their explicit level divisor on both axes.
    let p=select(uv*vec2f(extent)/vec2f(size),uv/f32(1u<<level),fixed_uv);
    if(linear) { return pc_round_sample(native_decoded_linear(level,p,extent,mode,lo,hi)); }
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

// The integer origin is transported separately from interpolated deltas. No
// float conversion of the 32-bit origin is permitted before the comparison.
fn source_depth(in: VOut) -> u32 {
    let setup=(in.si & ~VERTEX_SETUP_FLAGS)*STRIDE;
    let sampled_qmap=in.qmap_depth_origin_plus_one!=0u;
    let origin=select(setups[setup+48u],in.qmap_depth_origin_plus_one-1u,sampled_qmap);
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

fn native_destination(in: VOut) -> vec4u {
    return vec4u(round(clamp(textureLoad(dst_tex,vec2i(in.pos.xy),0),vec4f(0.0),vec4f(1.0))*255.0));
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
    let value=vec4u(round(textureLoad(src_tex,pixel,0)*255.0));
    let format=setups[b+47u]&15u;
    var raw=value.r|(value.g<<8u)|(value.b<<16u)|(value.a<<24u);
    if (format==2u || format==10u) { raw=native_pack16(value); }
    return unpack(convert(tex,raw));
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
fn native_surface_sample(tex: Tex,b: u32,uv: vec2f,size: vec2i,mode: vec2u,mn: vec2u,mx: vec2u,linear: bool) -> vec4f {
    if(!linear) {
        let cell=vec2i(floor(uv));
        let addressed=vec2i(wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x),wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y));
        return native_surface_tap(tex,b,vec2f(addressed)+fract(uv));
    }
    let logical=vec2f(f32(setups[b+44u]),f32(setups[b+45u]));
    var position=uv/logical;
    if(setups[b+46u]!=0u) {
        let xs=scene_x_scale(setups[b+46u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    let center=position*vec2f(textureDimensions(src_tex))-vec2f(0.5);
    let cell=vec2i(floor(center));
    let f=center-vec2f(cell);
    let a=native_surface_wrapped_tap(tex,b,cell,size,mode,mn,mx);
    let c=native_surface_wrapped_tap(tex,b,cell+vec2i(0,1),size,mode,mn,mx);
    let top=a+(native_surface_wrapped_tap(tex,b,cell+vec2i(1,0),size,mode,mn,mx)-a)*f.x;
    let bottom=c+(native_surface_wrapped_tap(tex,b,cell+vec2i(1,1),size,mode,mn,mx)-c)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

fn shade_source(in: VOut, b: u32, dsx: vec3f, dsy: vec3f) -> vec4i {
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
        let mip=native_mip_pick(b,select(in.st.z,1.0,(flags&F_FST)!=0u),linear);
        if (!PC_SCENE_RGBA8 && setups[b+52u]!=0u && (mip.level!=0u || mip.fraction!=0.0 || (source&4096u)==0u)) {
            let uv=vec2f(u,vv);
            let size=vec2i(sw,sh);
            let mode=vec2u(mu,mv);
            let mn=vec2u(minu,minv);
            let mx=vec2u(maxu,maxv);
            t=native_mip_sample(mip.level,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u);
            if(mip.fraction>0.0) {
                let next=native_mip_sample(mip.level+1u,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u);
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
                t = pc_round_sample(native_decoded_linear(0u,uv,size,mode,mn,mx));
            }
        } else if (PC_SCENE_RGBA8) {
            let image = setups[b + 42u];
            let format = scene_arena[image+7u];
            if (format == 0x204u || format == 0x404u) {
                let size=vec2<u32>(scene_arena[image+1u],scene_arena[image+2u]);
                // The film source's authored bias is half a destination
                // pixel (UV .5 for 1x, .25 for 2x). Hardware already
                // samples at pixel centres. Title UVs have their own phase.
                let bias=select(vec2<f32>(0.0),vec2<f32>(size)/vec2<f32>(1280.0,896.0),format==0x404u);
                t = pc_owned_sample(tex,scene_arena[image],size,vec2<f32>(u,vv)-bias,linear);
            } else if (material && (scene_arena[image + 7u] & 256u) == 0u) {
                t = pc_hd_material(b, vec2<f32>(u,vv), dx, dy);
            } else {
                t = pc_hd_sample(b, vec2<f32>(u,vv), linear);
            }
        } else if ((flags & F_BILINEAR) == 0u) {
            var xy = vec2<i32>(floor(vec2<f32>(u, vv)));
            if ((source & 64u) != 0u) {
                xy = indexed_composite_cell(in.pos.xy, b, in.cell_shift);
            }
            if ((source & 4u) != 0u) {
                let bounds = vec2<u32>(setups[b + 42u], setups[b + 43u]);
                xy = clamp(xy, vec2<i32>(bounds & vec2<u32>(65535u)), vec2<i32>(bounds >> vec2<u32>(16u)));
            }
            let x = u32(wrap_coord(xy.x, sw, mu, minu, maxu));
            let y = u32(wrap_coord(xy.y, sh, mv, minv, maxv));
            t = native_decoded_tap(0u,vec2i(i32(x),i32(y)));
        } else {
            let uv = vec2<f32>(u, vv);
            let size = vec2<i32>(sw, sh);
            let mode = vec2<u32>(mu, mv);
            let mn = vec2<u32>(minu, minv);
            let mx = vec2<u32>(maxu, maxv);
            var footprint = Footprint(1u, vec2<f32>(0.0));
            if (material) { footprint = pc_material_footprint(dx, dy); }
            if (footprint.count == 1u) {
                t = pc_round_sample(native_decoded_linear(0u, uv, size, mode, mn, mx));
            } else {
                var sum = vec4<f32>(0.0);
                for (var i = 0u; i < footprint.count; i++) {
                    sum += native_decoded_linear(0u, uv + pc_material_offset(footprint, i), size, mode, mn, mx);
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
    return vec4i(r,g,bl,a);
}

fn shade(in: VOut) -> Shaded {
    // Keep derivatives before all setup-dependent branches and discards.
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    let b=(in.si & ~VERTEX_SETUP_FLAGS)*STRIDE;
    let flags=setups[b];
    let modes=setups[b+7u];
    var previous=vec4u(0u);
    if (BMODE==5u) {
        if (setups[b+51u]==0u) { previous=native_destination(in); }
        if ((flags&F_DATE)!=0u && (((previous.a&128u)!=0u)!=((flags&F_DATM)!=0u))) { discard; }
        if (!HARDWARE_Z && (flags&F_ZTE)!=0u) {
            let test=(modes>>8u)&3u;
            if (test==0u) { discard; }
            if (test>=2u) {
                let z=source_depth(in);
                let old=textureLoad(dst_depth,vec2i(in.pos.xy),0).r & setups[b+23u];
                if ((test==2u && z<old) || (test==3u && z<=old)) { discard; }
            }
        }
    }
    if (STORAGE_DEPTH) {
        let old=textureLoad(dst_depth,vec2i(in.pos.xy),0).r;
        if (source_depth(in)<old) { discard; }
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
    if (!DEPTH_ONLY && ((PABE_PASS == 1u && (a & 128) == 0) ||
                        (PABE_PASS == 2u && (a & 128) != 0))) { discard; }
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
            if (FUSED_AFAIL && fail == 2u) {
                // Return the raw previous RGBA8; do not re-pack it under
                // the current frame format, apply FBMSK, blend, dither or FBA.
                return Shaded(vec3f(previous.rgb)/255.0,f32(previous.a)/255.0,0.0,1.0,false);
            } else if (FUSED_AFAIL && (fail == 1u || fail == 3u)) {
                keep_depth = true;
            } else if (DEPTH_ONLY) {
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
    s.keep_depth = keep_depth;
    var levels = vec3<f32>(f32(r & 255), f32(g & 255), f32(bl & 255));
    s.factor = f32(min(a, 128)) / 128.0;
    if (BMODE == 5u) {
        let dst=vec3i(previous.rgb);
        let src=vec3i(r,g,bl);
        var rgb=src;
        if ((flags&F_ABE)!=0u && ((flags&F_PABE)==0u || (a&128)!=0)) {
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
        if ((flags&F_DTHE)!=0u && (frame_format==2u || frame_format==10u)) {
            rgb+=vec3i(native_dither(in,b));
        }
        if ((flags&F_COLCLAMP)!=0u) { rgb=clamp(rgb,vec3i(0),vec3i(255)); }
        else { rgb=rgb&vec3i(255); }
        let alpha=u32(a&255)|select(0u,128u,(flags&F_FBA)!=0u);
        let mask=setups[b+4u]|select(0u,0xff000000u,keep_alpha);
        let output=native_frame_merge(vec4u(vec3u(rgb),alpha),previous,mask,frame_format);
        s.rgb=vec3f(output.rgb)/255.0;
        s.alpha=f32(output.a)/255.0;
        s.awrite=1.0;
        return s;
    } else if (BMODE == 4u) {
        let dst = vec3<i32>(round(textureLoad(dst_tex, vec2<i32>(in.pos.xy), 0).rgb * 255.0));
        let src = vec3<i32>(r, g, bl);
        // As is the shaded GS value, not the clamped WebGPU blend factor.
        // Shift the signed difference before clamping the final RGB.
        levels = vec3<f32>(clamp(dst + (((src - dst) * a) >> vec3<u32>(7u)), vec3<i32>(0), vec3<i32>(255)));
    } else if (BMODE != 0u) {
        let cf = select(a, i32(setups[b + 9u]&255u), BFAC == 1u);  // the chip's factor, 0x80 = 1.0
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

fn color(in: VOut, s: Shaded) -> vec4<f32> {
    // the output alpha: the card's blend factor when the draw blends with the shape's alpha (the chip counts 0x80 as 1.0), else the alpha itself

    var out_a = s.alpha;
    if ((setups[(in.si & ~VERTEX_SETUP_FLAGS) * STRIDE + 40u] & 1u) != 0u && !ALPHA_ONLY) {
        out_a = s.factor;
    }
    return vec4<f32>(s.rgb, out_a);
}

struct NativeOut {
    @location(0) color: vec4f,
    @location(1) integer_depth: u32,
}

@fragment
fn fs(in: VOut) -> NativeOut { return NativeOut(color(in,shade(in)),source_depth(in)); }

fn sample_depth(z: u32) -> f32 {
    // Float depth is only the hardware specialization and authored-effect
    // interoperability view. Its 24-bit contract matches native memory
    // import and authored-depth reconciliation even when integer Z is Z32.
    return f32(min(z,0xffffffu))/16777216.0;
}

struct DepthOut {
    @location(0) c: vec4<f32>,
    @location(1) integer_depth: u32,
    @builtin(frag_depth) z: f32,
}

@fragment
fn fs_depth(in: VOut) -> DepthOut {
    let s = shade(in);
    var z = source_depth(in);
    if (FUSED_AFAIL && !HARDWARE_Z && s.keep_depth) {
        // Re-emit all 32 previous bits, not the mask used for comparison.
        z = textureLoad(dst_depth,vec2i(in.pos.xy),0).r;
    }
    return DepthOut(color(in,s),z,sample_depth(z));
}

// One disjoint segment per *primitive*, allowing its samples to be captured
// with the normal raster coverage/interpolation without fragment ordering or
// atomics. The host clears presence and publishes the primitive order here.
@group(1) @binding(0) var<storage,read> field_meta: array<vec4u>;
@group(1) @binding(1) var<storage,read_write> field_samples: array<vec2u>;

// Same source transform and coverage as the ordinary motion pipeline.
@vertex
fn vs_motion_field(v: VIn, @location(6) endpoint: vec2f, @builtin(vertex_index) vertex_index: u32,
        @builtin(instance_index) shape: u32) -> VOut {
    var o=motion_vertex(v,endpoint,vertex_index,false);
    o.field_index=shape;
    return o;
}

fn field_address(shape: u32, at: vec2u) -> u32 {
    let r=field_meta[2u+2u*shape];
    let p=at-r.xy;
    if (any(p>=r.zw)) { return 0xffffffffu; }
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}

@fragment
fn fs_field_capture(in: VOut) -> @location(0) vec4f {
    let dsx=dpdxFine(in.st);
    let dsy=dpdyFine(in.st);
    let at=field_address(in.field_index,vec2u(in.pos.xy));
    if (at!=0xffffffffu) {
        // Gather keeps the source shader and the original Z16S alpha gate.
        let b=(in.si & ~VERTEX_SETUP_FLAGS)*STRIDE;
        let c=vec4u(shade_source(in,b,dsx,dsy));
        let packed=c.r|(c.g<<8u)|(c.b<<16u)|(c.a<<24u);
        // Keep the existing two-word sample: 16-bit Z, presence, 8-bit AREF.
        let depth_and_gate=source_depth(in)|0x10000u|((setups[b+8u]&255u)<<24u);
        field_samples[at]=vec2u(packed,depth_and_gate);
    }
    return vec4f(0.0); // color write mask is zero
}

@vertex
fn vs_field_resolve(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let p=vec2f(vec2u(i & 1u,i >> 1u))*4.0-vec2f(1.0);
    return vec4f(p,0.5,1.0);
}

struct FieldResolved {
    rgb: vec3i,
    z: u32,
    color_written: bool,
    depth_written: bool,
}
fn field_blend(dst: vec3i, packed: u32) -> vec3i {
    let cs=vec3i(vec3u(packed,packed>>8u,packed>>16u)&vec3u(255u));
    return clamp(dst+(((cs-dst)*i32(packed>>24u))>>vec3u(7u)),vec3i(0),vec3i(255));
}
fn field_resolve(pos: vec4f, color_work: bool) -> FieldResolved {
    let p=vec2i(pos.xy);
    var out: FieldResolved;
    out.z=textureLoad(dst_depth,p,0).r&0xffffu;
    if (color_work) { out.rgb=vec3i(round(textureLoad(dst_tex,p,0).rgb*255.0)); }
    for (var i=0u; i<field_meta[0].x; i++) {
        let addr=field_address(i,vec2u(p));
        if (addr==0xffffffffu) { continue; }
        let s=field_samples[addr];
        let z=s.y&0xffffu;
        if (s.y==0u || z<out.z) { continue; }
        let alpha=i32(s.x>>24u);
        if (color_work) {
            out.rgb=field_blend(out.rgb,s.x);
            out.color_written=true;
        }
        // GEQUAL against the immediately preceding accepted depth. FB_ONLY
        // failures still blend RGB, but must keep both physical Z planes.
        if (u32(alpha)>=(s.y>>24u)) { out.z=z; out.depth_written=true; }
    }
    return out;
}

@fragment
fn fs_field_color(@builtin(position) pos: vec4f) -> NativeOut {
    let r=field_resolve(pos,true);
    if (!r.color_written) { discard; }
    return NativeOut(vec4f(vec3f(r.rgb)/255.0,0.0),0u);
}

@fragment
fn fs_field_depth(@builtin(position) pos: vec4f) -> DepthOut {
    let r=field_resolve(pos,false);
    if (!r.depth_written) { discard; }
    return DepthOut(vec4f(0.0),r.z,sample_depth(r.z));
}

// The compute pass reads the existing attachments directly. The following
// render pass binds only this intermediate, never the live source views.
@group(0) @binding(9) var field_live_color: texture_2d<f32>;
@group(0) @binding(10) var field_live_depth: texture_2d<u32>;
@group(0) @binding(11) var<storage,read_write> field_results: array<vec2u>;

@compute @workgroup_size(8,8)
fn cs_field_resolve(@builtin(global_invocation_id) id: vec3u) {
    let bounds=field_meta[1];
    if (any(id.xy>=bounds.zw)) { return; }
    let at=bounds.xy+id.xy;
    var rgb=vec3i(0);
    var z=0u;
    var loaded_z=false;
    var color_written=false;
    var depth_written=false;
    for (var i=0u; i<field_meta[0].x; i++) {
        let addr=field_address(i,at);
        if (addr==0xffffffffu) { continue; }
        let s=field_samples[addr];
        let alpha=s.x>>24u;
        let aref=(s.y>>24u);
        // Zero changes no RGB, but passes the alpha gate at AREF=0.
        if (s.y==0u || (alpha==0u && aref!=0u)) { continue; }
        if (!loaded_z) {
            loaded_z=true;
            z=textureLoad(field_live_depth,vec2i(at),0).r&0xffffu;
        }
        let source_z=s.y&0xffffu;
        if (source_z<z) { continue; }
        if (!color_written) {
            color_written=true;
            rgb=vec3i(round(textureLoad(field_live_color,vec2i(at),0).rgb*255.0));
        }
        rgb=field_blend(rgb,s.x);
        if (alpha>=aref) { z=source_z; depth_written=true; }
    }
    let c=vec3u(rgb);
    let packed=c.r|(c.g<<8u)|(c.b<<16u)|select(0u,0x1000000u,color_written);
    field_results[id.y*bounds.z+id.x]=vec2u(packed,select(0u,z|0x10000u,depth_written));
}

fn field_result(p: vec4f) -> vec2u {
    let bounds=field_meta[1];
    let at=vec2u(p.xy)-bounds.xy;
    if (any(at>=bounds.zw)) { return vec2u(0u); }
    return field_results[at.y*bounds.z+at.x];
}

@fragment
fn fs_field_write_color(@builtin(position) pos: vec4f) -> NativeOut {
    let packed=field_result(pos).x;
    if ((packed&0x1000000u)==0u) { discard; }
    let rgb=vec3u(packed,packed>>8u,packed>>16u)&vec3u(255u);
    return NativeOut(vec4f(vec3f(rgb)/255.0,0.0),0u);
}

@fragment
fn fs_field_write_depth(@builtin(position) pos: vec4f) -> DepthOut {
    let packed=field_result(pos).y;
    if (packed==0u) { discard; }
    let z=packed&0xffffu;
    return DepthOut(vec4f(0.0),z,sample_depth(z));
}
