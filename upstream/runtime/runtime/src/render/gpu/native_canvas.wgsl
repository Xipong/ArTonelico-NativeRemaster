// Native UI coverage composed into independent color attachments.
struct Params { v: array<vec4<u32>,16>, }
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage,read> data: array<u32>;
@group(0) @binding(6) var<storage,read> cache: array<u32>;
@group(1) @binding(2) var<storage,read> ink_atlas: array<u32>;
fn prm(i:u32)->u32 {return params.v[i/4u][i%4u];}

fn native_ui_high_glyph() -> bool { return prm(13u) == 4u || prm(13u) == 6u; }
fn native_ui_glyph_at(logical: vec2<u32>, sub: vec2<u32>) -> u32 {
    let base = prm(6u);
    let high = native_ui_high_glyph();
    let side = select(24u, 96u, high);
    let tile = select(4u, 5u, high) + ((logical.y / 16u) * data[base] + logical.x / 16u) * 2u;
    let refs = data[base + tile];
    let count = data[base + tile + 1u];
    let density = prm(12u);
    var alpha = 0u;
    for (var i=0u; i<count; i+=1u) {
        let q = base + data[base+1u] + data[base+refs+i] * 3u;
        let origin = vec2<u32>(data[q], data[q+1u]) * density;
        let position = (logical*density + sub) * 24u;
        let extent = 14u*24u*density;
        if (any(position < origin) || any(position >= origin + vec2<u32>(extent))) { continue; }
        let src = (position-origin) * side / extent;
        let nibble = src.y*side + src.x;
        let packed = data[base + data[base+2u] + data[q+2u]*(side*side/8u) + nibble/8u];
        let a = ((packed >> ((nibble%8u)*4u)) & 15u) * data[base+3u] / 15u;
        alpha = max(alpha,a);
    }
    if (alpha == 0u) { return 0u; }
    return 0x00ffffffu | (alpha << 24u);
}

// Immutable text coverage uses the same four-sample canvas and filtering as
// dense RGBA. Only its small placement/colour descriptors change on a redraw.
// Resolve integer alpha before selecting overlapping ink, exactly as the CPU
// painter does; multiplying a rounded alpha would change coverage and ties.
fn native_ui_ink_at(sample: vec2<u32>) -> u32 {
    let base=prm(6u);
    let tile=4u+((sample.y/64u)*data[base]+sample.x/64u)*2u;
    let refs=data[base+tile];
    let count=data[base+tile+1u];
    var pixel=0u;
    for(var i=0u;i<count;i+=1u) {
        let q=base+data[base+1u]+data[base+refs+i]*8u;
        let p=vec2<i32>(sample)-bitcast<vec2<i32>>(vec2<u32>(data[q],data[q+1u]));
        let size=vec2<u32>(data[q+2u],data[q+3u]);
        if(any(p<vec2<i32>(0)) || any(p>=vec2<i32>(size))) {continue;}
        let coverage=ink_atlas[data[q+4u]+u32(p.y)*size.x+u32(p.x)];
        let rgba=data[q+6u];
        let opacity=rgba>>24u;
        if(coverage==0u || opacity==0u) {continue;}
        var rgb=rgba&0xffffffu;
        var alpha=0u;
        let mode=data[q+5u];
        if(mode==0u) {
            alpha=(coverage*opacity+7u)/15u;
        } else if(mode==2u) {
            alpha=(coverage*opacity+1105920u)/2211840u;
        } else {
            let bound=coverage>>8u;
            let fill=coverage&255u;
            if(bound==0u) {continue;}
            rgb=0u;
            for(var shift=0u;shift<24u;shift+=8u) {
                rgb|=((((rgba>>shift)&255u)*fill+255u*(bound-fill)+bound/2u)/bound)<<shift;
            }
            alpha=(bound*opacity+64u)/128u;
        }
        if(alpha!=0u && alpha>=pixel>>24u) {pixel=rgb|(alpha<<24u);}
    }
    return pixel;
}

// Ordered canvas composition on the independent PC scene attachment.
// Each invocation owns one destination texel throughout the dispatch.
@group(1) @binding(0) var pc_scene_color: texture_storage_2d<rgba8unorm, read_write>;

// Integrate each glyph directly on the 96-sample source grid when the producer
// proved its ink bounds disjoint. Clip to each spatial tile so a glyph listed
// in two tiles contributes only the area owned by each tile.
fn pc_scene_high_coverage(lo: vec2<f32>, hi: vec2<f32>) -> f32 {
    let first = vec2<u32>(floor(lo / 16.0));
    let end = vec2<u32>(ceil(hi / 16.0));
    let base = prm(6u);
    let atlas_scale = 96.0 / 14.0;
    var sum = 0.0;
    for (var ty = first.y; ty < end.y; ty += 1u) {
        for (var tx = first.x; tx < end.x; tx += 1u) {
            let tile_origin = vec2<f32>(f32(tx), f32(ty)) * 16.0;
            let tile_lo = max(lo, tile_origin);
            let tile_hi = min(hi, tile_origin + 16.0);
            let tile = 5u + (ty * data[base] + tx) * 2u;
            let refs = data[base + tile];
            let count = data[base + tile + 1u];
            for (var i = 0u; i < count; i += 1u) {
                let q = base + data[base + 1u] + data[base + refs + i] * 3u;
                let origin = vec2<f32>(f32(data[q]), f32(data[q + 1u])) / 24.0;
                let lower = clamp((tile_lo - origin) * atlas_scale, vec2<f32>(0.0), vec2<f32>(96.0));
                let upper = clamp((tile_hi - origin) * atlas_scale, vec2<f32>(0.0), vec2<f32>(96.0));
                if (any(upper <= lower)) { continue; }
                let begin = vec2<u32>(floor(lower));
                let finish = vec2<u32>(ceil(upper));
                let ink = base + data[base + 2u] + data[q + 2u] * 1152u;
                for (var sy = begin.y; sy < finish.y; sy += 1u) {
                    let wy = min(upper.y, f32(sy + 1u)) - max(lower.y, f32(sy));
                    for (var sx = begin.x; sx < finish.x; sx += 1u) {
                        let wx = min(upper.x, f32(sx + 1u)) - max(lower.x, f32(sx));
                        let nibble = sy * 96u + sx;
                        let a = (data[ink + nibble / 8u] >> ((nibble % 8u) * 4u)) & 15u;
                        sum += f32(a) * wx * wy;
                    }
                }
            }
        }
    }
    return sum * f32(data[base + 3u]) / (15.0 * atlas_scale * atlas_scale);
}

// Native text instances refer directly to the resident alpha4 outline cache.
// Integration takes place on the authored 4x logical lattice before output
// filtering, exactly matching the former integer area/nearest/halo rules.
fn resident_ink_nibble(tile: u32, x: i32, y: i32) -> u32 {
    let n = u32(y*96+x);
    return (cache[tile+n/8u] >> ((n%8u)*4u)) & 15u;
}
struct ResidentOutline {
    origin: vec2<i32>, cells: vec2<i32>, first: vec2<i32>, last: vec2<i32>, tile: u32, color: u32,
}
fn resident_outline(q: u32) -> ResidentOutline {
    let origin = vec2<i32>(bitcast<i32>(data[q]),bitcast<i32>(data[q+1u]));
    let cells = vec2<i32>(i32(data[q+2u]&65535u),i32(data[q+2u]>>16u));
    let color = data[q+3u];
    let tile = data[q+4u];
    let box = data[q+5u];
    let first = vec2<i32>(i32(box&255u),i32((box>>8u)&255u));
    let last = vec2<i32>(i32((box>>16u)&255u),i32(box>>24u));
    return ResidentOutline(origin,cells,first,last,tile,color);
}
fn resident_area_alpha(g: ResidentOutline, p: vec2<i32>) -> u32 {
    let lo = max(p*384-g.origin,g.first*g.cells);
    let hi = min((p+vec2<i32>(1))*384-g.origin,g.last*g.cells);
    if (any(hi<=lo)) {return 0u;}
    let begin=lo/g.cells;
    let end=(hi+g.cells-vec2<i32>(1))/g.cells;
    // Most admitted text sizes cover at most two atlas texels per axis.
    // Partition the clipped footprint at the first cell boundary; the
    // opposite weights become zero when both edges are in the same texel.
    if (all(end-begin<=vec2<i32>(2))) {
        let last=end-vec2<i32>(1);
        if (all(last==begin)) {
            let weight=hi-lo;
            let coverage=resident_ink_nibble(g.tile,begin.x,begin.y)*u32(weight.x*weight.y);
            return (coverage*(g.color>>24u)+1105920u)/2211840u;
        }
        let first_weight=min(hi,(begin+vec2<i32>(1))*g.cells)-lo;
        let second_weight=hi-lo-first_weight;
        let top=resident_ink_nibble(g.tile,begin.x,begin.y)*u32(first_weight.x)
              + resident_ink_nibble(g.tile,last.x,begin.y)*u32(second_weight.x);
        let bottom=resident_ink_nibble(g.tile,begin.x,last.y)*u32(first_weight.x)
                 + resident_ink_nibble(g.tile,last.x,last.y)*u32(second_weight.x);
        let coverage=top*u32(first_weight.y)+bottom*u32(second_weight.y);
        return (coverage*(g.color>>24u)+1105920u)/2211840u;
    }
    var coverage=0u;
    for(var sy=begin.y;sy<end.y;sy+=1) {
        let wy=min(hi.y,(sy+1)*g.cells.y)-max(lo.y,sy*g.cells.y);
        for(var sx=begin.x;sx<end.x;sx+=1) {
            let wx=min(hi.x,(sx+1)*g.cells.x)-max(lo.x,sx*g.cells.x);
            coverage+=resident_ink_nibble(g.tile,sx,sy)*u32(wx*wy);
        }
    }
    return (coverage*(g.color>>24u)+1105920u)/2211840u;
}
fn resident_ink_fill(p: vec2<i32>) -> u32 {
    if (any(p < vec2<i32>(0)) ||
        any(p >= vec2<i32>(i32(prm(4u))*4,i32(prm(5u))*4))) { return 0u; }
    let base = prm(6u);
    let kind = data[base+2u];
    let opacity = select(data[base+3u],128u,kind==2u);
    let bin = 4u+(u32(p.y)/64u*data[base]+u32(p.x)/64u)*2u;
    let refs = data[base+bin];
    let count = data[base+bin+1u];
    var pixel = 0u;
    for (var i=0u; i<count; i+=1u) {
        let q = base+data[base+1u]+data[base+refs+i]*7u;
        let g=resident_outline(q);
        var alpha = 0u;
        if (kind==0u) {
            alpha=resident_area_alpha(g,p);
            if(alpha!=0u && alpha>=pixel>>24u) {
                pixel=(g.color&0xffffffu)|(alpha<<24u);
            }
        } else {
            let center=p*384+vec2<i32>(192)-g.origin;
            if(any(center<g.first*g.cells)||any(center>=g.last*g.cells)){continue;}
            let at=center/g.cells;
            let a=resident_ink_nibble(g.tile,at.x,at.y);
            if(a!=0u) {
                alpha=(a*opacity+7u)/15u;
                pixel=max(pixel,(g.color&0xffffffu)|(alpha<<24u));
            }
        }
    }
    return pixel;
}
fn resident_ink_at(p: vec2<u32>) -> u32 {
    let point=vec2<i32>(p);
    let fill=resident_ink_fill(point);
    let base=prm(6u);
    if(data[base+2u]!=2u){return fill;}
    let a=fill>>24u;
    var bound=a;
    for(var dy=-4;dy<=4;dy+=4) {
        for(var dx=-4;dx<=4;dx+=4) {
            if(dx==0 && dy==0){continue;}
            bound=max(bound,resident_ink_fill(point+vec2<i32>(dx,dy))>>24u);
        }
    }
    if(bound==0u){return 0u;}
    let alpha=(bound*data[base+3u]+64u)/128u;
    if(alpha==0u){return 0u;}
    let rgb=vec3<u32>(fill&255u,(fill>>8u)&255u,(fill>>16u)&255u);
    let mix=(rgb*a+vec3<u32>(255u*(bound-a)+bound/2u))/bound;
    return mix.x|(mix.y<<8u)|(mix.z<<16u)|(alpha<<24u);
}

// The font atlas and a few rectangles are one native canvas. Sample the
// chrome from its logical bands and preserve subpixel filtering for the ink.
fn canvas_panel(ink: vec4<u32>, center: vec2<f32>) -> vec4<u32> {
    let chrome=prm(28u);
    if (chrome==0u) { return ink; }
    let base=prm(6u);
    let at=vec2<u32>(center);
    let bin=base+chrome+at.y/16u*2u;
    var background=0u;
    for (var index=data[bin];index<data[bin+1u];index+=3u) {
        let a=data[base+index];
        let b=data[base+index+1u];
        if (any(at<vec2<u32>(a&65535u,a>>16u)) || any(at>=vec2<u32>(b&65535u,b>>16u))) { continue; }
        background=data[base+index+2u];
        break;
    }
    let under=(background>>24u)*(128u-ink.a);
    let coverage=ink.a*128u+under;
    if (coverage==0u) { return vec4<u32>(0u); }
    let rgb=vec3<u32>(background&255u,(background>>8u)&255u,(background>>16u)&255u);
    return vec4<u32>((ink.rgb*(ink.a*128u)+rgb*under+coverage/2u)/coverage,
                     (coverage*prm(29u)+8192u)/16384u);
}

fn pc_scene_canvas_source(sample: vec2<u32>) -> vec4<u32> {
    let mode = prm(13u);
    let projection = prm(23u);
    // Source and canonical canvases share their unmodified coordinates.
    // Only this native target integrates the wider horizontal view.
    let origin = vec2<f32>(f32(bitcast<i32>(select(prm(2u),prm(25u),prm(27u)!=0u))),
                          f32(select(prm(3u),prm(26u),prm(27u)!=0u)));
    let source_extent = vec2<f32>(f32(prm(17u)), f32(prm(18u)));
    let inverse_x = select(1.0, 4.0/3.0, projection == 1u);
    var inverse_scale = source_extent / vec2<f32>(textureDimensions(pc_scene_color)) * vec2<f32>(inverse_x, 1.0);
    var source_left = vec2<f32>(select(0.0, -source_extent.x/6.0, projection == 1u), 0.0);
    if (projection > 1u) {
        let xs = bitcast<f32>(projection);
        inverse_scale.x /= xs;
        source_left.x = -0.5 * (1.0-xs) * source_extent.x / xs;
    }
    let width = prm(4u);
    let extent = vec2<f32>(f32(width), f32(prm(5u)));
    let lo = clamp(vec2<f32>(sample) * inverse_scale + source_left - origin, vec2<f32>(0.0), extent);
    let hi = clamp(vec2<f32>(sample + 1u) * inverse_scale + source_left - origin, vec2<f32>(0.0), extent);
    if (any(hi <= lo)) { return vec4<u32>(0u); }
    let pixel_area = inverse_scale.x * inverse_scale.y;
    let center=(lo+hi)*0.5;
    if (mode == 6u) {
        let a = u32(clamp(floor(pc_scene_high_coverage(lo, hi) / pixel_area + 0.5), 0.0, 128.0));
        return canvas_panel(vec4<u32>(255u,255u,255u,a),center);
    }

    let density = prm(12u);
    let lower = lo * f32(density);
    let upper = hi * f32(density);
    let begin = vec2<u32>(floor(lower));
    let finish = vec2<u32>(ceil(upper));
    // An output pixel often sees a single spatial bin. Its ordered
    // glyph list is then the same for every supersample of area ink.
    var single_area=false;
    var outline: ResidentOutline;
    if (mode==9u && all(begin/64u==(finish-1u)/64u)) {
        let base=prm(6u);
        if (data[base+2u]==0u) {
            let bin=base+4u+(begin.y/64u*data[base]+begin.x/64u)*2u;
            let count=data[bin+1u];
            if (count==0u) { return canvas_panel(vec4<u32>(0u),center); }
            if (count==1u) {
                let q=base+data[base+1u]+data[base+data[bin]]*7u;
                outline=resident_outline(q);
                single_area=true;
                if (any(vec2<i32>(finish)*384<=outline.origin+outline.first*outline.cells) ||
                    any(vec2<i32>(begin)*384>=outline.origin+outline.last*outline.cells)) {
                    return canvas_panel(vec4<u32>(0u),center);
                }
            }
        }
    }
    var rgb = vec3<f32>(0.0);
    var alpha = 0.0;
    for (var sy = begin.y; sy < finish.y; sy += 1u) {
        let wy = min(upper.y, f32(sy + 1u)) - max(lower.y, f32(sy));
        for (var sx = begin.x; sx < finish.x; sx += 1u) {
            let wx = min(upper.x, f32(sx + 1u)) - max(lower.x, f32(sx));
            let p = vec2<u32>(sx, sy);
            var src: u32;
            if (single_area) {
                src=(outline.color&0xffffffu)|(resident_area_alpha(outline,vec2<i32>(p))<<24u);
            } else if (mode == 9u) {
                src = resident_ink_at(p);
            } else if (mode == 8u) {
                src = native_ui_ink_at(p);
            } else if (mode >= 2u) {
                src = native_ui_glyph_at(p / density, p % density);
            } else {
                src = data[prm(6u) + sy * width * density + sx];
            }
            let a = f32(src >> 24u) * wx * wy;
            alpha += a;
            rgb += vec3<f32>(f32(src & 255u), f32((src >> 8u) & 255u), f32((src >> 16u) & 255u)) * a;
        }
    }
    let a = u32(clamp(floor(alpha / (pixel_area * f32(density * density)) + 0.5), 0.0, 128.0));
    if (a == 0u) { return canvas_panel(vec4<u32>(0u),center); }
    let ink=vec3<u32>(clamp(floor(rgb / alpha + 0.5),vec3<f32>(0.0),vec3<f32>(255.0)));
    return canvas_panel(vec4<u32>(ink,a),center);
}

fn pc_scene_canvas_over(dst: vec4<u32>, src: vec4<u32>, preserve_alpha: u32) -> vec4<f32> {
    var out = dst;
    if (src.a != 0u) {
        let rgb = vec3<i32>(dst.rgb) + (((vec3<i32>(src.rgb) - vec3<i32>(dst.rgb)) * i32(src.a)) >> vec3<u32>(7u));
        out = vec4<u32>(vec3<u32>(rgb), select(src.a, dst.a, preserve_alpha != 0u));
    }
    return vec4<f32>(out) / 255.0;
}

@compute @workgroup_size(8, 8)
fn pc_scene_canvas(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (any(gid.xy >= vec2<u32>(prm(21u), prm(22u)))) { return; }
    let p = gid.xy + vec2<u32>(prm(19u), prm(20u));
    let ink = pc_scene_canvas_source(p);
    if (ink.a == 0u) { return; }
    let dst = vec4<u32>(round(textureLoad(pc_scene_color, vec2<i32>(p)) * 255.0));
    textureStore(pc_scene_color, vec2<i32>(p), pc_scene_canvas_over(dst, ink, prm(11u)));
}

struct HeldCanvas {
    bounds: vec4<u32>,
    preserve_alpha: vec4<u32>,
}

@group(2) @binding(0) var held_canvas_output: texture_storage_2d<rgba8unorm, write>;
@group(2) @binding(1) var<storage, read_write> held_canvas_header: HeldCanvas;

@compute @workgroup_size(8, 8)
fn pc_scene_canvas_capture(@builtin(global_invocation_id) gid: vec3<u32>) {
    let bounds = vec4<u32>(prm(19u), prm(20u), prm(21u), prm(22u));
    if (any(gid.xy >= bounds.zw)) { return; }
    let preserve_alpha = prm(11u);
    if (all(gid.xy == vec2<u32>(0u))) {
        held_canvas_header.bounds = bounds;
        held_canvas_header.preserve_alpha = vec4<u32>(preserve_alpha, 0u, 0u, 0u);
    }
    let p = gid.xy + bounds.xy;
    let ink = pc_scene_canvas_source(p);
    textureStore(held_canvas_output, vec2<i32>(gid.xy), vec4<f32>(ink) / 255.0);
}

// This entry uses only the immutable ink and the intermediate color plane.
@group(0) @binding(7) var replay_color: texture_storage_2d<rgba8unorm, read_write>;
@group(0) @binding(8) var replay_ink: texture_2d<f32>;
@group(0) @binding(10) var<uniform> replay_canvas: HeldCanvas;

@compute @workgroup_size(8, 8)
fn pc_scene_canvas_replay(@builtin(global_invocation_id) gid: vec3<u32>) {
    let bounds = replay_canvas.bounds;
    if (any(gid.xy >= bounds.zw)) { return; }
    let ink = vec4<u32>(round(textureLoad(replay_ink, vec2<i32>(gid.xy), 0) * 255.0));
    if (ink.a == 0u) { return; }
    let p = vec2<i32>(gid.xy + bounds.xy);
    let dst = vec4<u32>(round(textureLoad(replay_color, p) * 255.0));
    textureStore(replay_color, p, pc_scene_canvas_over(dst, ink, replay_canvas.preserve_alpha.x));
}
