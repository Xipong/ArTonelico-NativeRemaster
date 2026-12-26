#ifndef AT1_RASTER_SAMPLING_GLSL
#define AT1_RASTER_SAMPLING_GLSL
#if defined(AT1_MAP_FEEDBACK) || defined(AT1_FIELD_INTERLOCK)
#define AT1_DECODED_FEEDBACK
#endif
#include "screen_setup.glsl"
#include "raster_parameters.glsl"
#include "raster_varyings.glsl"
layout(set=0,binding=4) uniform texture2D decoded_tex;
layout(set=0,binding=5) uniform sampler decoded_sampler;
layout(set=0,binding=6) uniform texture2D src_tex;
layout(set=0,binding=7) uniform texture2D dst_tex;
layout(set=0,binding=8) uniform utexture2D dst_depth;
#ifdef AT1_STOCK_LEVEL_ZERO
const bool stock_level_zero=true;
#else
const bool stock_level_zero=false;
#endif
#ifndef AT1_CAPTURED_BAND_ONLY
#define AT1_CAPTURED_BAND_ONLY false
#endif
#ifndef AT1_NATIVE_SURFACE_LEVEL_ZERO
#define AT1_NATIVE_SURFACE_LEVEL_ZERO 0
#endif
const bool captured_band_only=AT1_CAPTURED_BAND_ONLY;
const uint F_TME = 2u;
const uint F_FGE = 4u;
const uint F_FST = 16u;
const uint F_ATE = 64u;
const uint F_ZTE = 512u;
const uint F_TCC = 8192u;
const uint F_BILINEAR = 16384u;
const uint F_AEM = 32768u;
const uint F_CUTOUT_PADDING = 65536u;
const uint F_ACTOR_FILTER = 131072u;
const uint F_FBA = 4096u;
const uint F_ABE = 8u;
const uint F_DATE = 128u;
const uint F_DATM = 256u;
const uint F_PABE = 1024u;
const uint F_COLCLAMP = 2048u;
const uint MATERIAL_AF = 0x80000000u;
const uint TRUNCATE_TEST_ALPHA = 0x40000000u;
const uint AF_MAX_TAPS = 8u;
struct Tex { uint tpsm; uint ta0; uint ta1; bool aem; };
struct Shaded { vec4 color; bool keep_depth; };
struct SceneTexture {
    uint format; uvec2 size; ivec2 source; ivec2 origin; ivec2 scale;
    uvec2 mode; uvec2 mn; uvec2 mx;
};
struct Footprint { uint count; vec2 step; };
struct NativeMip { uint level; float fraction; bool linear; };

int projected_sprite_cell_x(int sample_x, int width, uint xform, uint projection) {
    precise float placement = xform == 1u ? 0.0 : uintBitsToFloat(xform);
    precise float target_x = float(sample_x - width) * view.x / (2.0 * float(width)) - placement;
    return int(floor(target_x / uintBitsToFloat(projection) + 0.5 * view.x));
}
#include "indexed_sprite_cell.glsl"

vec4 unpack(uint c) {
    return vec4(uvec4(c & 0xFFu, (c >> 8u) & 0xFFu, (c >> 16u) & 0xFFu, c >> 24u));
}

Tex load_tex(uint b) {
    return Tex(setups[b+14u],setups[b+20u]&255u,(setups[b+20u]>>8u)&255u,(setups[b]&F_AEM)!=0u);
}

uint target_raw(int x, int y) {
    uvec4 c = uvec4(clamp(texelFetch(src_tex,ivec2(x, y),int(0)) * 255.0 + vec4(0.5), vec4(0.0), vec4(255.0)));
    return c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
}

float scene_x_scale(uint projection) {
    if (projection == 0u) { return 1.0; }
    if (projection == 1u) { return 0.75; }
    return uintBitsToFloat(projection);
}

uint expand16(uint c, Tex t) {
    uint r = (c & 0x1Fu) << 3u;
    uint g = ((c >> 5u) & 0x1Fu) << 3u;
    uint b = ((c >> 10u) & 0x1Fu) << 3u;
    uint a = t.ta0;
    if ((c & 0x8000u) != 0u) {
        a = t.ta1;
    } else if (t.aem && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

uint convert(Tex t, uint raw) {
    switch (t.tpsm) {
    case 0x00u: case 0x30u:
        return raw;
    case 0x01u: case 0x31u: {
        uint a = t.ta0;
        if (t.aem && (raw & 0xFFFFFFu) == 0u) a = 0u;
        return (raw & 0xFFFFFFu) | (a << 24u);
    }
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au:
        return expand16(raw, t);
    default:
        return raw;
    }
}

int pc_hd_wrap(int p, int scale, int size, uint m, uint mn, uint mx) {
    switch (m) {
        case 0u: {
            int period = size * scale;
            if ((period & (period - 1)) == 0) return p & (period - 1);
            // GLSL remainder is undefined for negative operands. Wrap from
            // the preceding period without negating the most negative int.
            int index = (p < 0 ? ~p : p) % period;
            return p < 0 ? period - 1 - index : index;
        }
        case 1u: return clamp(p, 0, size * scale - 1);
        case 2u: return clamp(p, int(mn) * scale, max(int(mn) * scale, (int(mx) + 1) * scale - 1));
        default: {
            int t = ((p < 0)?((p - scale + 1) / scale):(p / scale));
            return int((uint(t) & mn) | mx) * scale + p - t * scale;
        }
    }
}

vec4 decoded_level_zero(ivec2 xy) {
    return roundEven(texelFetch(decoded_tex,xy,0)*255.0);
}

ivec2 pc_hd_cell(SceneTexture t, ivec2 p) {
    ivec2 offset = t.origin * t.scale;
    int x = pc_hd_wrap(p.x + offset.x, t.scale.x, t.source.x, t.mode.x, t.mn.x, t.mx.x) - offset.x;
    int y = pc_hd_wrap(p.y + offset.y, t.scale.y, t.source.y, t.mode.y, t.mn.y, t.mx.y) - offset.y;
    return clamp(ivec2(x,y), ivec2(0), ivec2(t.size) - 1);
}

SceneTexture pc_hd_texture(uint b) {
    uint h = b + 37u;
    uvec2 size = uvec2(setups[h], setups[h + 1u]);
    ivec2 origin = ivec2(int(setups[h + 2u]), int(setups[h + 3u]));
    uvec2 base = uvec2(setups[h + 4u], setups[h + 5u]);
    ivec2 scale = ivec2(size / base);
    uvec2 exp = uvec2(setups[b + 15u] & 255u, setups[b + 15u] >> 8u);
    uint modes = setups[b + 7u];
    uvec2 mode = uvec2((modes >> 24u) & 3u, (modes >> 26u) & 3u);
    uvec2 bounds = uvec2(setups[b + 18u], setups[b + 19u]);
    return SceneTexture(setups[h + 6u], size, ivec2(uvec2(1u) << exp), origin, scale,
                        mode, bounds & uvec2(65535u), bounds >> uvec2(16u));
}

bool pc_hd_direct(SceneTexture t) {
    return all(lessThan(t.mode,uvec2(2)) ) && all(equal(t.origin,ivec2(0))) &&
        all(equal(t.size,uvec2(t.source*t.scale))) && all(equal(uvec2(textureSize(decoded_tex,0)),t.size));
}

vec4 pc_hd_filtered(vec2 p, uvec2 size) {
    return textureLod(sampler2D(decoded_tex,decoded_sampler),p/vec2(size),0.0)*255.0;
}

// Wrap each axis once per endpoint. The diagonal pair specifies the
// complete 2x2 footprint even across a repeat or region boundary.
vec4 decoded_level_zero_bilinear(ivec2 a, ivec2 b, vec2 f) {
    precise vec4 tl=decoded_level_zero(a);
    precise vec4 bl=decoded_level_zero(ivec2(a.x,b.y));
    precise vec4 top=tl+(decoded_level_zero(ivec2(b.x,a.y))-tl)*f.x;
    precise vec4 bottom=bl+(decoded_level_zero(b)-bl)*f.x;
    return top+(bottom-top)*f.y;
}

vec4 pc_hd_linear(SceneTexture t, vec2 p, bool direct) {
    if(direct) return pc_hd_filtered(p,t.size);
    precise vec2 center=p-0.5;
    ivec2 cell=ivec2(floor(center));
    precise vec2 f=center-vec2(cell);
    return decoded_level_zero_bilinear(pc_hd_cell(t,cell),pc_hd_cell(t,cell+1),f);
}

vec4 pc_round_sample(vec4 c) {
    return floor(clamp(c + vec4(0.5), vec4(0.0), vec4(255.0)));
}

Footprint pc_material_footprint(vec2 dx, vec2 dy) {
    // dx,dy are columns of the screen-to-texel Jacobian. The eigenvectors
    // of J*transpose(J) are in texture space, unlike a max(dx,dy) estimate
    // which misses foreshortening when both screen axes have similar lengths.
    Footprint single = Footprint(1u, vec2(0.0));
    if (!(all(lessThanEqual(abs(dx),vec2(1e8))) && all(lessThanEqual(abs(dy),vec2(1e8))))) { return single; }
    precise float xx = dx.x*dx.x + dy.x*dy.x;
    precise float yy = dx.y*dx.y + dy.y*dy.y;
    precise float xy2 = 2.0 * (dx.x*dx.y + dy.x*dy.y);
    precise float d = xx - yy;
    precise float gap = length(vec2(d, xy2));
    precise float major = sqrt(0.5 * (xx + yy + gap));
    if (major < 1.5) { return single; }
    // det(J) = major * minor; avoid cancellation in the smaller eigenvalue.
    precise float minor = abs(dx.x*dy.y - dx.y*dy.x) / major;
    // Only this base level exists: bound the span as well as the number of
    // bilinear samples, and leave near-isotropic footprints on the old path.
    precise float span = min(major, float(AF_MAX_TAPS));
    precise float ratio = span / max(1.0, minor);
    if (!(ratio >= 1.5)) { return single; }
    precise vec2 axis = normalize(((d >= 0.0)?(vec2(gap+d, xy2)):(vec2(xy2, gap-d))));
    // The ratio decides whether to filter, not how often to sample this
    // base level. With no coarser mip, e.g. an 8x2 footprint at 4 taps
    // steps by two texels and can read only one phase of a repeating pattern.
    uint count = uint(ceil(span));
    return Footprint(count, axis * (span / float(count)));
}

vec2 pc_material_offset(Footprint f, uint i) {
    // Midpoints of equal intervals; the furthest possible centre is 3.5
    // texels away. The stock path's host proof includes the bilinear fringe.
    return clamp((float(i) - float(f.count - 1u)*0.5) * f.step, vec2(-3.5), vec2(3.5));
}

bool source_texture_has_alpha_test(uint b) {
    uint flags=setups[b];
    return ((flags&F_ATE)!=0u && (setups[b+7u]&7u)>1u) ||
           (flags&(F_PABE|F_ABE))==(F_PABE|F_ABE);
}

vec4 pc_hd_sample(uint b, vec2 uv, bool linear, vec4 world_bounds, bool exact) {
    SceneTexture t = pc_hd_texture(b);
    precise vec2 p = (uv - vec2(t.origin)) * vec2(t.scale);
    if (!linear || (t.format&256u)!=0u) {
        ivec2 tap = ivec2(floor(p));
        if ((setups[b + 25u] & 4u) != 0u) {
            // Keep subtexel detail inside the guest footprint, then apply
            // addressing. A guest span intentionally crossing the page edge
            // must still repeat; only extra native coverage is excluded.
            uvec2 bounds = uvec2(setups[b + 27u], setups[b + 28u]);
            ivec2 lo = ivec2(bounds & uvec2(65535u)) * t.scale;
            ivec2 hi = (ivec2(bounds >> uvec2(16u)) + 1) * t.scale - 1;
            if((setups[b+25u]&262144u)!=0u) {
                lo=(ivec2(world_bounds.xy)-t.origin)*t.scale;
                hi=(ivec2(world_bounds.zw)+ivec2(1)-t.origin)*t.scale-ivec2(1);
            }
            tap = clamp(tap, lo, hi);
        }
        return decoded_level_zero(pc_hd_cell(t,tap));
    }
    return pc_round_sample(pc_hd_linear(t,p,!exact && pc_hd_direct(t)));
}

vec4 pc_hd_material(uint b, vec2 uv, vec2 dx, vec2 dy, bool exact) {
    SceneTexture t = pc_hd_texture(b);
    precise vec2 scale = vec2(t.scale);
    precise vec2 p = (uv - vec2(t.origin)) * scale;
    bool direct=!exact && pc_hd_direct(t);
    Footprint footprint = pc_material_footprint(dx * scale, dy * scale);
    if (footprint.count == 1u) { return pc_round_sample(pc_hd_linear(t,p,direct)); }
    precise vec4 sum = vec4(0.0);
    for (uint i = 0u; i < footprint.count; i++) {
        sum += pc_hd_linear(t,p+pc_material_offset(footprint,i),direct);
    }
    return pc_round_sample(sum / float(footprint.count));
}

#ifndef AT1_HD_SAMPLE_ONLY
#define AT1_DECODED_PRECISION precise
#include "decoded_texture.glsl"
#undef AT1_DECODED_PRECISION

uint native_mip_level(uint level) {
#ifdef AT1_STOCK_LEVEL_ZERO
    // Level zero exists in every sampled view; the stock callers already
    // select it. Don't query the image's level count to clamp zero to zero.
    if(level==0u) return 0u;
#endif
    return min(level,uint(textureQueryLevels(decoded_tex))-1u);
}

vec4 native_decoded_tap(uint level, ivec2 xy) {
    uint mip=native_mip_level(level);
    return decoded_tap(xy,mip,textureSize(decoded_tex,int(mip)));
}

vec4 native_decoded_linear(uint level, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, bool exact) {
    return decoded_linear(native_mip_level(level),uv,size,mode,mn,mx,exact);
}

float gather_linear(vec4 taps, vec2 f) {
    precise vec4 t=roundEven(taps*255.0);
    precise float top=t.w+(t.z-t.w)*f.x;
    precise float bottom=t.x+(t.y-t.x)*f.x;
    return top+(bottom-top)*f.y;
}

vec4 covered_gather(ivec2 cell, ivec2 extent, vec2 f) {
    // Sample exactly between the four texel centers so the gather never
    // depends on subpixel filtering precision or the sampler's address mode.
    precise vec2 position=vec2(cell+1)/vec2(extent);
    precise float alpha=gather_linear(textureGather(sampler2D(decoded_tex,decoded_sampler),position,int(3)),f);
    if (alpha+0.5<1.0) { discard; }
    precise float r=gather_linear(textureGather(sampler2D(decoded_tex,decoded_sampler),position,int(0)),f);
    precise float g=gather_linear(textureGather(sampler2D(decoded_tex,decoded_sampler),position,int(1)),f);
    precise float b=gather_linear(textureGather(sampler2D(decoded_tex,decoded_sampler),position,int(2)),f);
    return vec4(r,g,b,alpha);
}

vec4 covered_linear(vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx) {
    precise vec2 center=uv-0.5;
    ivec2 cell=ivec2(floor(center));
    ivec2 extent=ivec2(uvec2(textureSize(decoded_tex,0)));
    bvec2 region=equal(mode,uvec2(2u));
    if (any(equal(mode,uvec2(3u))) || any(lessThan(cell,ivec2(0))) || any(greaterThanEqual(cell,min(size,extent)-1)) ||
        ((region.x && (cell.x<int(mn.x) || cell.x>=int(mx.x))) || (region.y && (cell.y<int(mn.y) || cell.y>=int(mx.y))))) {
        return native_decoded_linear(0u,uv,size,mode,mn,mx,true);
    }
    return covered_gather(cell,extent,center-vec2(cell));
}

vec4 decoded_point(uint b, uint source, vec2 pos, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, vec4 world_bounds) {
    return native_decoded_tap(0u,decoded_point_cell(b,source,pos,uv,size,mode,mn,mx,world_bounds));
}

NativeMip native_mip_pick(uint b, float q, bool linear) {
    uint mip=setups[b+36u];
    if(mip==0u) { return NativeMip(0u,0.0,linear); }
    precise float bias=float(int(((mip>>16u)&4095u)<<20u)>>20u)/16.0;
    precise float lod=bias;
    if((mip&1u)==0u) {
        precise float effective_q=((q==0.0)?(1.0):(q));
        lod=log2(1.0/max(abs(effective_q),1e-30))*float(1u<<((mip>>8u)&3u))+bias;
    }
    uint highest=min((mip>>1u)&7u,6u);
    uint minification=(mip>>5u)&7u;
    if(!(lod>0.0)) { return NativeMip(0u,0.0,((mip>>4u)&1u)!=0u); }
    if(minification<2u) { return NativeMip(0u,0.0,(minification&1u)!=0u); }
    if(highest==0u) { return NativeMip(0u,0.0,minification>=4u); }
    if((minification&1u)==0u) { return NativeMip(uint(min(floor(lod+0.5),float(highest))),0.0,minification>=4u); }
    precise float whole=floor(lod);
    if(whole>=float(highest)) { return NativeMip(highest,0.0,minification>=4u); }
    return NativeMip(uint(whole),lod-whole,minification>=4u);
}

vec4 native_mip_sample(uint level, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, bool linear, bool fixed_uv, bool exact) {
    ivec2 extent=max(size>>uvec2(level),ivec2(1));
    uvec2 lo=mn>>uvec2(level);
    uvec2 hi=mx>>uvec2(level);
    // STQ remains normalized after an axis has reached one texel. FST
    // coordinates retain their explicit level divisor on both axes.
    precise vec2 p=((fixed_uv)?(uv/float(1u<<level)):(uv*vec2(extent)/vec2(size)));
    if(linear) { return pc_round_sample(native_decoded_linear(level,p,extent,mode,lo,hi,exact)); }
    ivec2 cell=ivec2(floor(p));
    return native_decoded_tap(level,ivec2(wrap_coord(cell.x,extent.x,mode.x,lo.x,hi.x),wrap_coord(cell.y,extent.y,mode.y,lo.y,hi.y)));
}

int effect_floor_div(int n, int d) {
    return ((n<0)?(n-d+1):(n)) / d;
}

int pc_native_effect_axis(int p, int physical, int logical, uint mode, uint mn, uint mx) {
    if (mode < 2u && p>=0 && p<physical) { return p; }
    if (mode == 0u) { return p-effect_floor_div(p,physical)*physical; }
    // Determine the guest cell containing the actual physical sample centre.
    // Clamp the guest address while preserving the tap's within-cell phase.
    // At a noninteger density the translated centre can fall between physical
    // samples, so round to the nearest centre inside the addressed cell.
    int q = effect_floor_div((2*p+1)*logical,2*physical);
    int cell = wrap_coord(q,logical,mode,mn,mx);
    if (cell == q) { return p; }
    int at = cell*2*physical+logical-1;
    int first = at/(2*logical);
    int last = (at+2*physical)/(2*logical)-1;
    int shift = effect_floor_div((cell-q)*2*physical+logical,2*logical);
    // A reduced viewport can have no physical centre in this guest cell.
    if (first>last) { return clamp(p+shift,0,physical-1); }
    return clamp(p+shift,first,last);
}

vec4 pc_native_effect_sample(Tex t, vec2 uv, ivec2 logical, uvec2 mode, uvec2 mn, uvec2 mx) {
    ivec2 physical = ivec2(uvec2(textureSize(src_tex,0)));
    precise vec2 p = uv * (vec2(physical)/vec2(logical)) - vec2(0.5);
    ivec2 a = ivec2(floor(p));
    precise vec2 f = p-vec2(a);
    int x0 = pc_native_effect_axis(a.x,physical.x,logical.x,mode.x,mn.x,mx.x);
    int x1 = pc_native_effect_axis(a.x+1,physical.x,logical.x,mode.x,mn.x,mx.x);
    int y0 = pc_native_effect_axis(a.y,physical.y,logical.y,mode.y,mn.y,mx.y);
    int y1 = pc_native_effect_axis(a.y+1,physical.y,logical.y,mode.y,mn.y,mx.y);
    precise vec4 c00 = unpack(convert(t,target_raw(x0,y0)&0xffffu));
    precise vec4 c10 = unpack(convert(t,target_raw(x1,y0)&0xffffu));
    precise vec4 c01 = unpack(convert(t,target_raw(x0,y1)&0xffffu));
    precise vec4 c11 = unpack(convert(t,target_raw(x1,y1)&0xffffu));
    precise vec4 top = c00+(c10-c00)*f.x;
    precise vec4 bottom = c01+(c11-c01)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

// World triangle origins are 24-bit codes. Saturating the delta to this
// range before addition gives the same clamped integer for all source Z.
uint world_triangle_depth(RasterVertex frag, uint maximum) {
    int delta=int(clamp(floor(frag.depth_delta),-16777216.0,16777216.0));
    uint z=uint(max(0,int(frag.world_depth_origin_plus_one)-1+delta));
    return min(z,maximum);
}

uint source_depth(RasterVertex frag) {
#ifdef AT1_MAP_FEEDBACK
    // Both ordered paths require Z16 or Z16S and World triangle geometry.
    return world_triangle_depth(frag,65535u);
#else
    uint setup=setup_base(frag.si);
    bool sampled_qmap=frag.world_depth_origin_plus_one!=0u;
    uint origin=((sampled_qmap)?(frag.world_depth_origin_plus_one-1u):(setups[setup+32u]));
    uint z=origin;
    if (setups[setup+33u]!=0u || sampled_qmap) {
        precise float step=floor(frag.depth_delta);
        if (step>=0.0) {
            if (step>=4294967296.0) { z=0xffffffffu; }
            else {
                uint delta=uint(step);
                z=((delta>0xffffffffu-origin)?(0xffffffffu):(origin+delta));
            }
        } else {
            if (-step>=4294967296.0) { z=0u; }
            else { z=origin-min(origin,uint(-step)); }
        }
    }
    return min(z,setups[setup+23u]);
#endif
}

vec4 destination_sample(RasterVertex frag, bool local, vec4 attachment) {
    if (local) { return attachment; }
    return texelFetch(dst_tex,ivec2(frag.pos.xy),int(0));
}

ivec3 native_rgb_operand(uint selector, ivec3 source, ivec3 destination) {
    if (selector==0u) { return source; }
    if (selector==1u) { return destination; }
    return ivec3(0);
}

uint native_pack16(uvec4 value) {
    return (value.r>>3u) | ((value.g>>3u)<<5u) | ((value.b>>3u)<<10u) | ((value.a>>7u)<<15u);
}

uvec4 native_byte_frame_merge(uvec4 value, uvec4 previous, uint mask, uint format) {
    uint effective=mask|((format==1u)?(0xff000000u):(0u));
    uvec4 lanes=uvec4(effective&255u,(effective>>8u)&255u,(effective>>16u)&255u,effective>>24u);
    return (value&~lanes)|(previous&lanes);
}

// Preserve authored high-bit FBMSK and alpha. A fully masked RGB lane
// retains all eight bits; otherwise its new low bits belong to the incoming color.
uvec4 native_frame_merge(uvec4 value, uvec4 previous, uint mask, uint format, bool full_rgb) {
    if (format==2u || format==10u) {
        uvec4 masks=uvec4(mask&255u,(mask>>8u)&255u,(mask>>16u)&255u,mask>>24u);
        uint packed_mask=native_pack16(masks);
        uint packed_value=(native_pack16(value)&~packed_mask)|(native_pack16(previous)&packed_mask);
        uvec4 result=uvec4((packed_value&31u)<<3u,((packed_value>>5u)&31u)<<3u,((packed_value>>10u)&31u)<<3u,((packed_value>>15u)&1u)<<7u);
        if (full_rgb) {
            uvec3 low_mask=uvec3(equal(masks.rgb&uvec3(248u),uvec3(248u)))*7u;
            result.rgb|=(value.rgb&(uvec3(7u)&~low_mask))|(previous.rgb&low_mask);
        }
        return result;
    }
    return native_byte_frame_merge(value,previous,mask,format);
}

vec4 native_surface_pixel(Tex tex, uint b, ivec2 pixel) {
    uvec4 value=uvec4(roundEven(texelFetch(src_tex,pixel,int(0))*255.0));
    uint storage=setups[b+31u];
    uint format=storage&15u;
    uint raw=value.r|(value.g<<8u)|(value.b<<16u)|(value.a<<24u);
    if (format==2u || format==10u) { raw=native_pack16(value); }
    vec4 decoded=unpack(convert(tex,raw));
    // Apply the original TA0/TA1 and AEM decision before filtering without
    // discarding native RGB precision on a rendered surface read.
    if ((storage&0x100u)!=0u && (tex.tpsm==2u || tex.tpsm==10u))
        decoded.rgb=vec3(value.rgb); // unpack() and filtering use byte values.
    return decoded;
}

vec4 native_surface_tap(Tex tex, uint b, vec2 uv) {
    ivec2 dimensions=ivec2(uvec2(textureSize(src_tex,0)));
    precise vec2 logical=vec2(float(setups[b+28u]),float(setups[b+29u]));
    if(any(lessThan(uv,vec2(0.0))) || any(greaterThanEqual(uv,logical))) {
        return native_decoded_tap(0u,ivec2(floor(uv)));
    }
    precise vec2 position=uv/logical;
    if (setups[b+30u]!=0u) {
        precise float xs=scene_x_scale(setups[b+30u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    ivec2 pixel=clamp(ivec2(floor(position*vec2(dimensions))),ivec2(0),dimensions-ivec2(1));
    return native_surface_pixel(tex,b,pixel);
}

vec4 native_surface_wrapped_tap(Tex tex, uint b, ivec2 pixel, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx) {
    precise vec2 dimensions=vec2(uvec2(textureSize(src_tex,0)));
    precise vec2 logical=vec2(float(setups[b+28u]),float(setups[b+29u]));
    precise vec2 normalized=(vec2(pixel)+vec2(0.5))/dimensions;
    if(setups[b+30u]!=0u) {
        precise float xs=scene_x_scale(setups[b+30u]);
        normalized.x=(normalized.x-0.5*(1.0-xs))/xs;
    }
    precise vec2 uv=normalized*logical;
    ivec2 cell=ivec2(floor(uv));
    ivec2 addressed=ivec2(wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x),wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y));
    return native_surface_tap(tex,b,vec2(addressed)+fract(uv));
}

vec2 native_surface_filter_center(uint b, vec2 uv) {
    precise vec2 logical=vec2(float(setups[b+28u]),float(setups[b+29u]));
    precise vec2 position=uv/logical;
    if(setups[b+30u]!=0u) {
        precise float xs=scene_x_scale(setups[b+30u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    return position*vec2(uvec2(textureSize(src_tex,0)))-vec2(0.5);
}

vec4 native_surface_sample(Tex tex, uint b, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, bool linear) {
    // Interior FST sprites have a bounded chart at level zero. Every
    // bilinear tap already names a physical texel in the captured surface.
    bool interior=(setups[b+25u]&2097152u)!=0u && setups[b+36u]==0u;
    if(!linear) {
        if(interior && all(greaterThanEqual(uv,vec2(0.0))) && all(lessThan(uv,vec2(size)))) {
            return native_surface_tap(tex,b,uv);
        }
        ivec2 cell=ivec2(floor(uv));
        ivec2 addressed=ivec2(wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x),wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y));
        return native_surface_tap(tex,b,vec2(addressed)+fract(uv));
    }
    precise vec2 center=native_surface_filter_center(b,uv);
    ivec2 cell=ivec2(floor(center));
    precise vec2 f=center-vec2(cell);
    if(interior) {
        ivec2 last=ivec2(uvec2(textureSize(src_tex,0)))-1;
        ivec2 lo=clamp(cell,ivec2(0),last);
        ivec2 hi=clamp(cell+1,ivec2(0),last);
        precise vec4 a=native_surface_pixel(tex,b,lo);
        precise vec4 c=native_surface_pixel(tex,b,ivec2(lo.x,hi.y));
        precise vec4 top=a+(native_surface_pixel(tex,b,ivec2(hi.x,lo.y))-a)*f.x;
        precise vec4 bottom=c+(native_surface_pixel(tex,b,hi)-c)*f.x;
        return pc_round_sample(top+(bottom-top)*f.y);
    }
    precise vec4 a=native_surface_wrapped_tap(tex,b,cell,size,mode,mn,mx);
    precise vec4 c=native_surface_wrapped_tap(tex,b,cell+ivec2(0,1),size,mode,mn,mx);
    precise vec4 top=a+(native_surface_wrapped_tap(tex,b,cell+ivec2(1,0),size,mode,mn,mx)-a)*f.x;
    precise vec4 bottom=c+(native_surface_wrapped_tap(tex,b,cell+ivec2(1,1),size,mode,mn,mx)-c)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

vec4 captured_band_rgb(Tex tex, uvec3 rgb) {
    return unpack(convert(tex,rgb.x|(rgb.y<<8u)|(rgb.z<<16u)));
}

vec4 captured_band_tap(Tex tex, ivec2 pixel, ivec2 first, ivec2 last) {
    uvec3 rgb=uvec3(roundEven(texelFetch(src_tex,clamp(pixel,first,last),int(0)).rgb*255.0));
    return captured_band_rgb(tex,rgb);
}

uvec3 backdrop_edge(int column, int row, vec2 chart) {
    precise float py=(float(row)+chart.x)*chart.y;
    int y=min(int(py),textureSize(src_tex,0).y-1);
    return uvec3(roundEven(texelFetch(src_tex,ivec2(column,y),0).rgb*255.0));
}
#include "backdrop_surround.glsl"

vec4 captured_backdrop_band(Tex tex, uint b, vec2 uv, bool linear) {
    precise float width=640.0;
    precise float height=448.0;
    precise float top=float(setups[b+28u]);
    precise float padding=float(setups[b+29u]);
    precise vec2 xy=uv+vec2(-padding,top)-vec2(0.5);
    precise vec2 extent=vec2(uvec2(textureSize(src_tex,0)));
    precise float xs=scene_x_scale(setups[b+30u]);
    precise float offset=0.5*(1.0-xs);
    precise float left=offset*extent.x;
    precise float right=(offset+xs)*extent.x;
    precise float yscale=extent.y/height;
    ivec2 first=ivec2(floor(vec2(left,top*yscale)));
    ivec2 last=min(ivec2(ceil(vec2(right,(top+32.0)*yscale)))-ivec2(1),ivec2(extent)-ivec2(1));
    precise vec2 position=vec2((xy.x/width*xs+offset)*extent.x,xy.y*yscale);
    // A physical menu band owns the complete retained scene. The 640
    // guest columns only describe its center. Use the same projection as
    // the neutral full-frame copy, including taps crossing the old seam.
    // Ordinary unpadded bands must still clamp to their authored crop.
    bool wide_band=padding!=0.0 && xs<1.0;
    if (wide_band) {
        first.x=0;
        last.x=int(extent.x)-1;
    }
    if (wide_band ? (position.x<0.0 || position.x>=extent.x) : (xy.x<0.0 || xy.x>=width)) {
        precise float scale=float(setups[b+31u]);
        bool right_edge=xy.x>=width;
        precise float edge=((right_edge)?(width-1.0):(0.0))+0.5/scale;
        precise float row=(floor(xy.y)+0.5/scale)*yscale;
        ivec2 pixel=ivec2(vec2((edge/width*xs+offset)*extent.x,row));
        if (wide_band) pixel.x=right_edge ? last.x : first.x;
        uvec3 sampled=uvec3(roundEven(texelFetch(src_tex,clamp(pixel,first,last),int(0)).rgb*255.0));
        // A shifted band can expose space beyond the retained raster.
        // Start the fallback there, not at the former 4:3 boundary.
        precise float apron=wide_band ? width*offset/xs : 0.0;
        precise float distance=right_edge ? floor(xy.x-width-apron) : -1.0-floor(xy.x+apron);
        if (padding!=0.0) {
            int y=clamp(int(floor(xy.y)),int(top),int(top)+31);
            sampled=backdrop_surround(sampled,clamp(pixel.x,first.x,last.x),y,int(height),
                vec2(0.5/scale,yscale),uint(max(distance,0.0)),96u,uvec3(12u,16u,26u));
        }
        return captured_band_rgb(tex,sampled);
    }
    if (!linear) {
        return captured_band_tap(tex,ivec2(floor(position)),first,last);
    }
    precise vec2 center=position-vec2(0.5);
    ivec2 cell=ivec2(floor(center));
    precise vec2 frac=fract(center);
    precise vec4 a=captured_band_tap(tex,cell,first,last);
    precise vec4 c=captured_band_tap(tex,cell+ivec2(0,1),first,last);
    precise vec4 upper=mix(a,captured_band_tap(tex,cell+ivec2(1,0),first,last),frac.x);
    precise vec4 lower=mix(c,captured_band_tap(tex,cell+ivec2(1,1),first,last),frac.x);
    return pc_round_sample(mix(upper,lower,frac.y));
}

vec4 ordered_surface_texel(Tex tex, uint b, vec2 position, bool linear) {
    // Admission proves point UVs with an exact translation, optionally at
    // a fixed bilinear phase. The ordered image has the target extent.
    ivec2 shift=ivec2(int(setups[b+28u]),int(setups[b+29u]));
    ivec2 p=ivec2(position)+shift;
    precise vec4 c00=unpack(convert(tex,target_raw(p.x,p.y)));
    if (!linear) return c00;
    uvec2 rem=uvec2(setups[b+30u],setups[b+31u]);
    bvec2 centered=equal(rem,uvec2(0));
    if (all(centered)) return c00;
    precise vec2 f=vec2(rem)*(1.0/256.0);
    // A translated footprint can land exactly on a texel center in either
    // axis. Do not fetch the same image locations twice in that case.
    ivec2 step=ivec2(not(centered));
    precise vec4 c11=unpack(convert(tex,target_raw(p.x+step.x,p.y+step.y)));
    if (any(centered)) return pc_round_sample(c00+(c11-c00)*(f.x+f.y));
    precise vec4 c10=unpack(convert(tex,target_raw(p.x+1,p.y)));
    precise vec4 c01=unpack(convert(tex,target_raw(p.x,p.y+1)));
    precise vec4 top=c00+(c10-c00)*f.x;
    precise vec4 bottom=c01+(c11-c01)*f.x;
    return pc_round_sample(top+(bottom-top)*f.y);
}

// RGB24 source-over uses the same premultiplied bytes and attachment
// weight for local reads, paired depth and ordered interlock coverage.
vec4 repeat_coverage_color(ivec4 rgba) {
    precise float weight=float(rgba.a)/128.0;
    precise vec3 rgb=vec3(rgba.rgb)/255.0;
    rgb*=weight;
    return vec4(rgb,weight);
}

ivec4 repeat_modulate_source(RasterVertex frag) {
    // Repeat on both axes of the complete level-zero view. Keep GS
    // interpolation in byte space so fractional coverage uses the same AREF.
    uint setup=setup_base(frag.si),uniform_texel=setups[setup+37u];
    ivec4 texel;
    if(uniform_texel!=0u) {
        uint rgba=setups[setup+38u];
        texel=ivec4((uvec4(rgba)>>uvec4(0,8,16,24))&uvec4(255));
    }
    if(uniform_texel!=3u) {
        ivec2 size=textureSize(decoded_tex,0);
        float q=frag.st.z==0.0 ? 1.0 : frag.st.z;
        precise vec2 center=frag.st.xy/q*vec2(size)-0.5;
        ivec2 cell=ivec2(floor(center)), mask=size-1;
        precise vec2 f=center-vec2(cell);
        ivec2 a=cell&mask,b=(a+1)&mask;
        if(uniform_texel==1u) {
            // The immutable decoded view has one RGB value. Gather only its
            // varying alpha at the exact intersection of the wrapped POT taps;
            // original ST/Q and GS interpolation weights never reach a sampler.
            precise vec2 intersection=vec2(a+1)/vec2(size);
            precise float alpha=gather_linear(textureGather(sampler2D(decoded_tex,decoded_sampler),intersection,3),f);
            texel.a=int(floor(clamp(alpha+0.5,0.0,255.0)));
        } else texel=ivec4(pc_round_sample(decoded_level_zero_bilinear(a,b,f)));
    }
    float bias=(frag.si&TRUNCATE_TEST_ALPHA)!=0u ? 0.0 : 0.001;
    precise vec4 color=frag.col+vec4(0.001,0.001,0.001,bias);
    return clamp((texel*ivec4(color))>>7,ivec4(0),ivec4(255));
}

#ifdef AT1_STOCK_MODEL_TRIANGLES
// Point and four-tap filters use the same immutable GS address transform.
// For repeat modes the bitwise step wraps signed coordinates. For clamp
// modes it is the identity. Finally restrict every address to the bound view.
ivec2 stock_triangle_cell(ivec2 cell, ivec2 mask, ivec2 bits, ivec2 low, ivec2 high, ivec2 last) {
    return min(clamp((cell&mask)|bits,low,high),last);
}

vec4 stock_triangle_sample(uint b, vec2 uv, ivec2 size, uint flags) {
    ivec2 extent=textureSize(decoded_tex,0);
    uint address=setups[b+31u];
    ivec2 mask=ivec2(setups[b+26u],setups[b+27u]);
    uint packed_bits=setups[b+30u];
    ivec2 bits=ivec2(packed_bits&65535u,packed_bits>>16u);
    uvec2 bounds=uvec2(setups[b+28u],setups[b+29u]);
    ivec2 low=ivec2(bounds&65535u),high=ivec2(bounds>>16u);
    if ((flags&F_BILINEAR)==0u) {
        ivec2 p=stock_triangle_cell(ivec2(floor(uv)),mask,bits,low,high,extent-1);
        return decoded_level_zero(p);
    }
    bool exact=(raster.pc_coverage!=0u || raster.pc_exact_texel_filter!=0u) &&
        (flags&F_TCC)!=0u && source_texture_has_alpha_test(b);
    if (!exact && (address&1u)!=0u && all(equal(extent,size))) {
        bvec2 region=notEqual(uvec2(address)&uvec2(2u,4u),uvec2(0));
        precise vec2 position=clamp(uv,mix(vec2(-1e30),vec2(low)+0.5,region),
            mix(vec2(1e30),vec2(high)+0.5,region));
        return pc_round_sample(textureLod(sampler2D(decoded_tex,decoded_sampler),position/vec2(size),0.0)*255.0);
    }
    precise vec2 center=uv-0.5;
    ivec2 cell=ivec2(floor(center));
    precise vec2 f=center-vec2(cell);
    ivec2 a=stock_triangle_cell(cell,mask,bits,low,high,extent-1);
    ivec2 b1=stock_triangle_cell(cell+1,mask,bits,low,high,extent-1);
#ifdef AT1_STOCK_MODEL_COVERAGE
    // A contiguous 2x2 footprint can reject zero opacity with one alpha
    // gather. At an address seam the exact taps below remain independent.
    if (exact && (address&1u)!=0u && (flags&(F_TCC|F_ATE))==(F_TCC|F_ATE) &&
        (setups[b+7u]&0x330007u)==5u && (setups[b+8u]&255u)!=0u && raster.pc_premultiply==1u &&
        all(equal(a,cell)) && all(equal(b1,cell+1)))
        return pc_round_sample(covered_gather(cell,extent,f));
#endif
    return pc_round_sample(decoded_level_zero_bilinear(a,b1,f));
}
#endif

#if defined(AT1_MAP_FEEDBACK) && defined(AT1_STOCK_LEVEL_ZERO) && !defined(AT1_MAP_READ_ONLY_DEPTH)
// Ordered map draws compare alpha only after exact byte-space filtering.
vec4 ordered_level_zero(uint b, vec2 uv, ivec2 size, bool linear) {
    uvec2 modes=uvec2(setups[b+7u]>>24u,setups[b+7u]>>26u)&3u;
    uvec2 bounds=uvec2(setups[b+18u],setups[b+19u]);
    uvec2 lo=bounds&65535u, hi=bounds>>16u;
    if (linear) return pc_round_sample(decoded_exact_linear(0u,uv,size,modes,lo,hi,textureSize(decoded_tex,0),false));
    ivec2 p=ivec2(floor(uv));
    return native_decoded_tap(0u,ivec2(wrap_coord(p.x,size.x,modes.x,lo.x,hi.x),
                                      wrap_coord(p.y,size.y,modes.y,lo.y,hi.y)));
}
#endif

// Warp only the fractional bilinear weight. Across each texel boundary
// keep a one-raster-pixel ramp with quadratic shoulders of radius 0.20 px.
// Its slope joins the flat interior continuously, even on mirrored parts.
vec2 actor_uv(vec2 uv, vec2 dx, vec2 dy) {
    vec2 rate = sqrt(dx*dx + dy*dy);
    vec2 offset = uv - floor(uv) - 0.5;
    // A texel boundary is at integer UV, halfway between texel centers.
    vec2 distance_px = (0.5 - abs(offset)) / max(rate, vec2(1e-8));
    vec2 shoulder = max(vec2(0.7) - distance_px, vec2(0.0));
    vec2 weight = mix(shoulder*shoulder / 0.8, 0.5 - distance_px, lessThan(distance_px, vec2(0.3)));
    // Fade back to ordinary bilinear before adjacent shoulders overlap.
    vec2 strength = 1.0 - smoothstep(vec2(1.0/1.7), vec2(1.0/1.4), rate);
    return uv + strength * (sign(offset)*weight - offset);
}

ivec4 source_rgba(RasterVertex frag, uint b, vec3 dsx, vec3 dsy, bool field, bool covered) {
#ifdef AT1_COVERED_BILLBOARD
    // Ordered fixed-UV MODULATE uses the same four authored taps both for
    // foliage and actors. Material admission determines padding support.
    const bool exact_billboard=true;
    uint flags = (setups[b] & (F_ACTOR_FILTER | F_FGE | F_CUTOUT_PADDING)) | F_TME | F_FST | F_TCC | F_BILINEAR;
    uint modes = setups[b + 7u] & 0x0f000000u;
#else
    const bool exact_billboard=false;
    uint flags = setups[b];
    uint modes = setups[b + 7u];
#endif
    int r = int(frag.col.x + 0.001);
    int g = int(frag.col.y + 0.001);
    int bl = int(frag.col.z + 0.001);
    // The flat-channel interpolation guard must not push a genuinely
    // fractional vertex alpha across a GS material's coverage threshold.
    precise float alpha_bias = (((frag.si & TRUNCATE_TEST_ALPHA) != 0u)?(0.0):(0.001));
    int a = int(frag.col.w + alpha_bias);
    if ((flags & F_TME) != 0u) {
        uint tw = setups[b + 15u] & 0xFFu;
        uint th = setups[b + 15u] >> 8u;
#ifdef AT1_NATIVE_SURFACE_FIXED_POINT
        precise float u=frag.st.x/16.0;
        precise float vv=frag.st.y/16.0;
#else
        precise float u;
        precise float vv;
        if ((flags & F_FST) != 0u) {
            u = frag.st.x / 16.0;
            vv = frag.st.y / 16.0;
            if ((flags & F_ACTOR_FILTER) != 0u) {
                vec2 filtered = actor_uv(vec2(u,vv), dsx.xy/16.0, dsy.xy/16.0);
                u = filtered.x;
                vv = filtered.y;
            }
        } else {
            precise float q = frag.st.z;
            if (q == 0.0) {
                q = 1.0;
            }
            u = frag.st.x / q * float(1u << tw);
            vv = frag.st.y / q * float(1u << th);
        }
#endif
        precise vec4 t;
#if !AT1_NATIVE_SURFACE_LEVEL_ZERO
#if !defined(AT1_DECODED_FEEDBACK) && !defined(AT1_STOCK_MODEL_TRIANGLES)
        if (!field && (setups[b+25u] & 32u) != 0u) {
            // Stock 1:1 sprites such as the title's 640x32 upload strips use
            // half-texel endpoints. Native subpixels past the last GS sample
            // must stay on its texel, not wrap into row zero or an atlas neighbour.
            // The original point/linear filter remains in force inside the art.
            uvec2 bounds = uvec2(setups[b+26u],setups[b+27u]);
            precise vec2 lo = vec2(bounds & uvec2(65535u)) + vec2(0.5);
            precise vec2 hi = vec2(bounds >> uvec2(16u)) + vec2(0.5);
            precise vec2 uv = clamp(vec2(u,vv),lo,hi);
            u=uv.x; vv=uv.y;
        }
#endif
        bool cutout=(flags&F_CUTOUT_PADDING)!=0u;
        if (cutout || exact_billboard) {
            uvec2 wrap=uvec2(modes>>24u,modes>>26u)&3u;
            uvec2 region=uvec2(setups[b+18u],setups[b+19u]);
            t=pc_round_sample(decoded_exact_linear(0u,vec2(u,vv),ivec2(1u<<tw,1u<<th),
                wrap,region&65535u,region>>16u,textureSize(decoded_tex,0),cutout));
        } else
#endif
        {
#if defined(AT1_MAP_FEEDBACK) && defined(AT1_STOCK_LEVEL_ZERO) && !defined(AT1_MAP_READ_ONLY_DEPTH)
        t=ordered_level_zero(b,vec2(u,vv),ivec2(1u<<tw,1u<<th),(flags&F_BILINEAR)!=0u);
#elif defined(AT1_STOCK_MODEL_TRIANGLES)
        t=stock_triangle_sample(b,vec2(u,vv),ivec2(1u<<tw,1u<<th),flags);
#else
        uint mu = (modes >> 24u) & 3u;
        uint mv = (modes >> 26u) & 3u;
        uint minu = setups[b + 18u] & 0xFFFFu;
        uint maxu = setups[b + 18u] >> 16u;
        uint minv = setups[b + 19u] & 0xFFFFu;
        uint maxv = setups[b + 19u] >> 16u;
        int sw = int(1u << tw);
        int sh = int(1u << th);
        Tex tex = load_tex(b);
#ifdef AT1_DECODED_FEEDBACK
        // Ordered World/Field feedback admits decoded texels only. World
        // carries its optional AF marker independently in frag.si.
        const uint source_flags=0u;
#else
        uint source_flags=field ? 0u : setups[b+25u];
#endif
#ifdef AT1_NATIVE_SURFACE_FIXED_POINT
        const bool linear=false;
#else
        bool linear = (flags & F_BILINEAR) != 0u;
#endif
#if AT1_NATIVE_SURFACE_LEVEL_ZERO
        if ((source_flags & 4096u) != 0u) {
            t=native_surface_sample(tex,b,vec2(u,vv),ivec2(sw,sh),uvec2(mu,mv),uvec2(minu,minv),uvec2(maxu,maxv),linear);
        } else {
            t=ordered_surface_texel(tex,b,frag.pos.xy,linear);
        }
#else
        uint source = source_flags;
        // A conditional alpha gate is discrete: texture interpolation must
        // not cross AREF just because a native UNORM sampler rounds differently.
        // Leave proven all-pass/all-fail PC draws and RGB-only textures on
        // hardware filtering; retain exact taps for the actual coverage gate.
#if defined(AT1_MAP_READ_ONLY_DEPTH)
        // This stock color-only material has no alpha coverage gate. Match
        // ordinary native filtering, including any PABE exact-alpha need.
        bool exact_texel_filter=source_texture_has_alpha_test(b);
#elif defined(AT1_DECODED_FEEDBACK)
        // GEQUAL alpha coverage always needs the exact GS bilinear taps.
        const bool exact_texel_filter=true;
#else
        // Check the uniform native-pass contract before fetching the alpha
        // test operands. Unconditional RGB-only passes need no exact taps.
        bool exact_texel_filter=field || ((raster.pc_material==0u ||
            ((raster.pc_coverage!=0u || raster.pc_exact_texel_filter!=0u) && (flags&F_TCC)!=0u)) &&
            source_texture_has_alpha_test(b));
#endif
#ifndef AT1_STOCK_LEVEL_ZERO
        // The admitted native level-zero program needs only decoded point or
        // bilinear samples. Exclude alternate resource paths from its SPIR-V.
#ifdef AT1_DECODED_FEEDBACK
        const bool replacement=false;
#else
        bool replacement=!field && raster.pc_scene_rgba8!=0u;
#endif
        bool direct_color = tex.tpsm == 0u || tex.tpsm == 1u || tex.tpsm == 2u || tex.tpsm == 0x0Au;
#ifdef AT1_FIELD_INTERLOCK
        const bool material=false;
#else
        bool material = !field && (frag.si & MATERIAL_AF) != 0u && (source & ~1048576u) == 0u && linear &&
                       (flags & F_ZTE) != 0u && ((modes >> 8u) & 2u) != 0u && (replacement || direct_color);
#endif
        precise vec2 dx = vec2(0.0);
        precise vec2 dy = vec2(0.0);
        if (material) {
            if ((flags & F_FST) != 0u) {
                dx = dsx.xy / 16.0;
                dy = dsy.xy / 16.0;
            } else if (frag.st.z > 0.0) {
                precise float inv_q = 1.0 / frag.st.z;
                precise vec2 normalized = frag.st.xy * inv_q;
                // Quotient rule on S/Q and T/Q measures the local projected
                // footprint without evaluating a possibly singular neighbour Q.
                precise vec2 scale = vec2(float(sw), float(sh)) * inv_q;
                dx = (dsx.xy - normalized * dsx.z) * scale;
                dy = (dsy.xy - normalized * dsy.z) * scale;
            }
        }
        NativeMip mip=native_mip_pick(b,(((flags&F_FST)!=0u)?(1.0):(frag.st.z)),linear);
#ifndef AT1_DECODED_FEEDBACK
        if (captured_band_only) {
            t=captured_backdrop_band(tex,b,frag.st.xy/16.0,linear);
        } else if ((source & 4194304u) != 0u) {
            t=captured_backdrop_band(tex,b,vec2(u,vv),mip.linear);
        } else
#endif
        if (!replacement && setups[b+36u]!=0u && (mip.level!=0u || mip.fraction!=0.0 || (source&4096u)==0u)) {
            precise vec2 uv=vec2(u,vv);
            ivec2 size=ivec2(sw,sh);
            uvec2 mode=uvec2(mu,mv);
            uvec2 mn=uvec2(minu,minv);
            uvec2 mx=uvec2(maxu,maxv);
            t=native_mip_sample(mip.level,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u,exact_texel_filter);
            if(mip.fraction>0.0) {
                precise vec4 next=native_mip_sample(mip.level+1u,uv,size,mode,mn,mx,mip.linear,(flags&F_FST)!=0u,exact_texel_filter);
                t=pc_round_sample(t+(next-t)*mip.fraction);
            }
        }
#ifndef AT1_DECODED_FEEDBACK
        else if ((source & 4096u) != 0u) {
            t=native_surface_sample(tex,b,vec2(u,vv),ivec2(sw,sh),uvec2(mu,mv),uvec2(minu,minv),uvec2(maxu,maxv),mip.linear);
        } else if ((source & 8u) != 0u) {
            t=ordered_surface_texel(tex,b,frag.pos.xy,linear);
        } else if ((source & 16u) != 0u) {
            precise vec2 phase = vec2(uintBitsToFloat(setups[b+28u]),uintBitsToFloat(setups[b+29u]));
            precise vec2 uv = vec2(u,vv)-phase;
            ivec2 size = ivec2(sw,sh);
            uvec2 mode = uvec2(mu,mv);
            uvec2 mn = uvec2(minu,minv);
            uvec2 mx = uvec2(maxu,maxv);
            if ((source & 256u) != 0u) {
                t = pc_native_effect_sample(tex,uv,size,mode,mn,mx);
            } else {
                t = pc_round_sample(native_decoded_linear(0u,uv,size,mode,mn,mx,true));
            }
        } else if (replacement) {
            uint format=setups[b+43u];
            // Replacements own only level zero, but TEX1 can still switch
            // between point and linear filtering at that level.
            if (material && mip.linear && (format&256u)==0u) {
                t = pc_hd_material(b, vec2(u,vv), dx, dy, exact_texel_filter);
            } else {
                t = pc_hd_sample(b,vec2(u,vv),mip.linear,frag.world_uv_bounds,exact_texel_filter);
            }
        }
#endif
        else
#endif
        if ((flags & F_BILINEAR) == 0u) {
            t=decoded_point(b,source,frag.pos.xy,vec2(u,vv),ivec2(sw,sh),uvec2(mu,mv),
                uvec2(minu,minv),uvec2(maxu,maxv),frag.world_uv_bounds);
        } else {
            precise vec2 uv = vec2(u, vv);
            ivec2 size = ivec2(sw, sh);
            uvec2 mode = uvec2(mu, mv);
            uvec2 mn = uvec2(minu, minv);
            uvec2 mx = uvec2(maxu, maxv);
#ifndef AT1_STOCK_LEVEL_ZERO
            Footprint footprint = Footprint(1u, vec2(0.0));
            if (material) { footprint = pc_material_footprint(dx, dy); }
#endif
#if !defined(AT1_MAP_FEEDBACK) && !defined(AT1_FIELD_INTERLOCK)
            // Ordered storage programs always pass covered=false. Exclude
            // this discard-bearing branch before optimization: some glslang
            // versions retain its OpKill even after inlining the constant.
            if (covered && stock_level_zero && exact_texel_filter && uint(textureQueryLevels(decoded_tex))==1u &&
                (flags&(F_TCC|F_ATE))==(F_TCC|F_ATE) && (modes&0x330007u)==5u && (setups[b+8u]&255u)>0u && raster.pc_premultiply==1u) {
                // MODULATE/TCC maps zero texture alpha to zero source weight.
                // GEQUAL with a positive AREF rejects it and retains both Z views.
                t = pc_round_sample(covered_linear(uv,size,mode,mn,mx));
            } else
#endif
#ifndef AT1_STOCK_LEVEL_ZERO
            if (footprint.count!=1u) {
                precise vec4 sum = vec4(0.0);
                for (uint i = 0u; i < footprint.count; i++) {
                    sum += native_decoded_linear(0u, uv + pc_material_offset(footprint, i), size, mode, mn, mx,exact_texel_filter);
                }
                t = pc_round_sample(sum / float(footprint.count));
            } else
#endif
            {
                t = pc_round_sample(native_decoded_linear(0u, uv, size, mode, mn, mx,exact_texel_filter));
            }
        }
#endif
#endif
        }
        int tr = int(t.x);
        int tg = int(t.y);
        int tb = int(t.z);
        int ta = int(t.w);
        bool tcc = (flags & F_TCC) != 0u;
        switch (((field)?(0u):((modes >> 20u) & 3u))) {
            case 0u: {
                r = clamp((tr * r) >> 7u, 0, 255);
                g = clamp((tg * g) >> 7u, 0, 255);
                bl = clamp((tb * bl) >> 7u, 0, 255);
                if (tcc) {
                    a = clamp((ta * a) >> 7u, 0, 255);
                }
             break; }
            case 1u: {
                r = tr;
                g = tg;
                bl = tb;
                if (tcc) {
                    a = ta;
                }
             break; }
            case 2u: {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = clamp(ta + a, 0, 255);
                }
             break; }
            default: {
                r = clamp(((tr * r) >> 7u) + a, 0, 255);
                g = clamp(((tg * g) >> 7u) + a, 0, 255);
                bl = clamp(((tb * bl) >> 7u) + a, 0, 255);
                if (tcc) {
                    a = ta;
                }
             break; }
        }
    }
    if ((flags & F_FGE) != 0u) {
        int f = int(frag.fog + 0.001);
        uint fc = setups[b + 21u];
        r = (f * r + (255 - f) * int(fc & 0xFFu)) >> 8u;
        g = (f * g + (255 - f) * int((fc >> 8u) & 0xFFu)) >> 8u;
        bl = (f * bl + (255 - f) * int((fc >> 16u) & 0xFFu)) >> 8u;
    }
    return ivec4(r,g,bl,a);
}

ivec4 shade_source(RasterVertex frag, uint b, vec3 dsx, vec3 dsy) {
    return source_rgba(frag,b,dsx,dsy,false,false);
}

// Match the once-rounded CPU projection even when the driver lowers fma
// to separate float operations. A discrete edge is an integer; its offset
// from center fits 12 significant bits for a <=4096-wide logical chart.
float discrete_edge(float offset,float scale,float center) {
    precise float head=uintBitsToFloat(floatBitsToUint(scale)&0xfffff000u);
    precise float major=offset*head;
    precise float minor=offset*(scale-head);
    precise float edge=center+major;
    precise float residual=(center-edge)+major;
    return edge+(residual+minor);
}

// Exact half-open test: 2*edge*pixels > (2*x+1)*logical. Projected
// edges and pixel centers can both round to the same float after scaling.
// For a positive binary32 edge, 2*edge = significand / 2^shift. Subtract
// one before the shift so equality stays on the left of the cell.
bool discrete_after(float edge,uint pixels,uint sample_x2) {
    if(edge<=0.0) {return false;}
    uint bits=floatBitsToUint(edge);
    uint shift=149u-(bits>>23u); // >=10 for a chart up to 4096 wide
    uint high,low;
    umulExtended((bits&0x7fffffu)|0x800000u,pixels,high,low);
    high-=uint(low==0u);
    low-=1u;
    if(shift>=32u) {
        // A 24 by 32 bit product has at most 56 bits.
        return shift<56u && (high>>(shift-32u))>=sample_x2;
    }
    return ((high<<(32u-shift))|(low>>shift))>=sample_x2;
}

RasterVertex discrete_fragment(RasterVertex raw) {
    RasterVertex result=raw;
    if(raw.line_info.x==0.0) {return result;}
    precise float scale=raw.line_info.w;
    uvec2 pixel=uvec2(raw.pos.xy);
    uvec2 pixels=uvec2(uint(raw.line_info.z),uint(view.z));
    uvec2 size=uvec2(view.xy);
    precise float center=view.x*0.5;
    // Invert the physical sample center only to locate candidate steps.
    // The projected cell edges below decide ownership, including exact ties.
    uint sample_x2=(pixel.x*2u+1u)*size.x;
    uint row=((pixel.y*2u+1u)*size.y)/(pixels.y*2u);
    precise vec2 cell=vec2(floor((float(sample_x2)*0.5/float(pixels.x)-center)/scale+center),float(row));
    uint b=setup_base(raw.si);
    uvec4 clip=uvec4(setups[b+10u]&65535u,setups[b+11u]&65535u,setups[b+10u]>>16u,setups[b+11u]>>16u);
    result.line_info.x=-1.0;
    precise vec2 start=raw.line_xy.xy;precise vec2 delta=raw.line_xy.zw-start;
    precise float steps=raw.line_info.x-1.0;
    precise float count=max(1.0,steps);
    uint axis=((abs(delta.x)>=abs(delta.y))?(0u):(1u));
    precise float estimate=0.0;
    if(steps>0.0) {estimate=(cell[axis]-start[axis])*steps/delta[axis];}
    int first=int(floor(estimate))-1;
    for(int candidate=0;candidate<4;candidate++) {
        int k=first+candidate;
        if(k<0 || float(k)>=count) {continue;}
        precise float t=0.0;
        if(steps>0.0) {t=float(k)/steps;}
        precise vec2 p=start+delta*t;
        precise vec2 rounded=sign(p)*floor(abs(p)+vec2(0.5));
        if(any(lessThan(rounded,vec2(clip.xy))) || any(greaterThan(rounded,vec2(clip.zw)))) {continue;}
        if(rounded.y!=float(row)) {continue;}
        precise float lx=discrete_edge(rounded.x-center,scale,center);
        precise float rx=discrete_edge(rounded.x+1.0-center,scale,center);
        // Keep fractional Hor+ edges until the half-open pixel test, just
        // like projected_sample_start on the authored screen path.
        if(discrete_after(lx,pixels.x,sample_x2) ||
           !discrete_after(rx,pixels.x,sample_x2)) {continue;}
        result.line_info.x=raw.line_info.x;
        result.col=trunc(raw.line_color0+(raw.line_color1-raw.line_color0)*t);
        result.st=raw.line_st0.xyz*(1.0-t)+raw.line_st1.xyz*t;
        result.fog=trunc(raw.line_st0.w+(raw.line_st1.w-raw.line_st0.w)*t);
        result.depth_delta=floor(raw.line_info.y*t);
        return result;
    }
    return result;
}

#endif // AT1_HD_SAMPLE_ONLY
#endif
