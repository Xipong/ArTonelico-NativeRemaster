#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_depth.glsl"

ivec3 native_blend_rgb(uint b, uint modes, ivec3 src, int a, uvec4 previous) {
    ivec3 dst=ivec3(previous.rgb);
    ivec3 source_a=native_rgb_operand((modes>>12u)&3u,src,dst);
    ivec3 source_b=native_rgb_operand((modes>>14u)&3u,src,dst);
    ivec3 source_d=native_rgb_operand((modes>>18u)&3u,src,dst);
    uint factor=(modes>>16u)&3u;
    int c=int(setups[b+9u]&255u);
    if (factor==0u) { c=a; }
    if (factor==1u) { c=(((setups[b+3u]&15u)==1u)?(128):(int(previous.a))); }
    return (((source_a-source_b)*c)>>uvec3(7u))+source_d;
}

Shaded native_shaded(RasterVertex frag, uint b, ivec4 rgba, uvec4 previous, bool keep_alpha, bool keep_depth) {
    uint flags=setups[b];
    uint modes=setups[b+7u];
    uint native_color=setups[b+51u];
    uint native_color_mode=native_color&7u;
    bool native_alpha_fail_depth=(native_color&8u)!=0u;
    int r=rgba.r; int g=rgba.g; int bl=rgba.b; int a=rgba.a;
    Shaded s;
    s.keep_depth=keep_depth;
    s.factor=float(min(a,128))/128.0;
    ivec3 src=ivec3(r,g,bl);
    ivec3 rgb=src;
    if (native_color_mode==3u || native_color_mode==4u) {
        int c=((((modes>>16u)&3u)==2u)?(int(setups[b+9u]&255u)):(a));
        // Arithmetic right shift of the negative GS term is floor;
        // reverse subtract therefore needs ceil of its positive magnitude.
        int bias=((native_color_mode==4u)?(127):(0));
        rgb=(src*c+ivec3(bias))>>uvec3(7u);
    } else if (raster.bmode==5u && native_color_mode!=2u && (flags&F_ABE)!=0u &&
               ((flags&F_PABE)==0u || (a&128)!=0)) {
        rgb=native_blend_rgb(b,modes,src,a,previous);
    }
    uint frame_format=setups[b+3u]&15u;
    if (raster.bmode==5u && (flags&F_DTHE)!=0u && (frame_format==2u || frame_format==10u)) {
        rgb+=ivec3(native_dither(frag,b));
    }
    if ((flags&F_COLCLAMP)!=0u) { rgb=clamp(rgb,ivec3(0),ivec3(255)); }
    else { rgb=rgb&ivec3(255); }
    uint alpha=uint(a&255)|(((flags&F_FBA)!=0u)?(128u):(0u));
    uvec4 result_value=uvec4(uvec3(rgb),alpha);
    if (raster.bmode==5u) {
        uint mask=setups[b+4u]|((keep_alpha)?(0xff000000u):(0u));
        result_value=native_frame_merge(result_value,previous,mask,frame_format);
    }
    s.rgb=vec3(result_value.rgb)/255.0;
    s.alpha=((native_alpha_fail_depth && native_color_mode==1u)?(1.0):(float(result_value.a)/255.0));
    s.awrite=1.0;
    return s;
}

Shaded shade_screen(RasterVertex frag, bool local, vec4 attachment) {
    // Keep derivatives before all setup-dependent branches and discards.
    precise vec3 dsx=dFdxFine(frag.st);
    precise vec3 dsy=dFdyFine(frag.st);
    if(frag.line_info.x<0.0) {discard;}
    uint b=setup_base(frag.si);
    uint flags=setups[b];
    uint modes=setups[b+7u];
    // 0: exact ordered destination read; 1: destination-independent
    // integer result_value; 2: unit attachment blend; 3/4: integer source product
    // for attachment add/reverse subtract. Z remains independent.
    uint native_color=setups[b+51u];
    uint native_color_mode=native_color&7u;
    bool native_alpha_fail_depth=(native_color&8u)!=0u;
    uvec4 previous=uvec4(0u);
    if (raster.bmode>=5u) {
        if (raster.bmode==5u) {
            if (native_color_mode==0u) { previous=uvec4(roundEven(clamp(destination_sample(frag,local,attachment),vec4(0.0),vec4(1.0))*255.0)); }
            if ((flags&F_DATE)!=0u && (((previous.a&128u)!=0u)!=((flags&F_DATM)!=0u))) { discard; }
        }
        if (!(raster.hardware_z!=0u) && (flags&F_ZTE)!=0u) {
            uint test=(modes>>8u)&3u;
            if (test==0u) { discard; }
            if (test>=2u) {
                uint z=source_depth(frag);
                uint old=texelFetch(dst_depth,ivec2(frag.pos.xy),0).r & setups[b+23u];
                if ((test==2u && z<old) || (test==3u && z<=old)) { discard; }
            }
        }
    }
    uint scan_mask=(modes>>28u)&3u;
    if (scan_mask>=2u) {
        uint row=((2u*uint(frag.pos.y)+1u)*uint(view.y))/(2u*uint(view.z));
        if ((row&1u)==(scan_mask&1u)) { discard; }
    }
    ivec4 rgba=shade_source(frag,b,dsx,dsy);
    int r=rgba.r; int g=rgba.g; int bl=rgba.b; int a=rgba.a;
    // Test the shaded alpha, AFTER texture function and BEFORE FBA writes
    // its forced bit. For split AFAIL draws, only the colour passes use
    // this gate; the depth pass must also see samples from the plain gate.
    if (!(raster.depth_only!=0u) && ((raster.pabe_pass == 1u && (a & 128) == 0) ||
                        (raster.pabe_pass == 2u && (a & 128) != 0))) { discard; }
    bool keep_alpha = false;
    bool keep_depth = false;
    if ((flags & F_ATE) != 0u) {
        uint av = uint(a);
        uint aref = setups[b + 8u]&255u;
        bool ok = false;
        switch (modes & 7u) {
            case 0u: {
                ok = false; break;
            }
            case 1u: {
                ok = true; break;
            }
            case 2u: {
                ok = av < aref; break;
            }
            case 3u: {
                ok = av <= aref; break;
            }
            case 4u: {
                ok = av == aref; break;
            }
            case 5u: {
                ok = av >= aref; break;
            }
            case 6u: {
                ok = av > aref; break;
            }
            default: {
                ok = av != aref; break;
            }
        }
        // what a failed test does is the chip's AFAIL: 0 keep (nothing written), 1 frame only, 2 depth only, 3 colour only.
        // The first draw (colour) drops the pixel for 0 and 2; the depth-only draw drops it for everything but 2.
        uint fail = (modes >> 4u) & 3u;
        if (!ok && fail == 3u) {
            keep_alpha = true;
        }
        if (!ok) {
            if ((raster.fused_afail!=0u) && fail == 2u) {
                // Return the raw previous RGBA8; do not re-pack it under
                // the current frame format, apply FBMSK, blend, dither or FBA.
                return Shaded(vec3(previous.rgb)/255.0,float(previous.a)/255.0,0.0,1.0,false);
            } else if (native_alpha_fail_depth) {
                // Both outcomes write Z. Zero is neutral for additive and
                // reverse-subtract blending; zero alpha also keeps RGB
                // when the material normally replaces the attachment.
                return Shaded(vec3(0.0),0.0,0.0,1.0,false);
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
            } else if (fail == 0u || (fail == 2u && (modes & 7u) != 0u)) {  // (a test that never passes with "depth only on failure" is one draw with the colour mask off: classify() frag hwdraw.cpp, the depth must be written)
                discard;
            }
        }
    }
    Shaded s;
    s.keep_depth = keep_depth;
    precise vec3 levels = vec3(float(r & 255), float(g & 255), float(bl & 255));
    s.factor = float(min(a, 128)) / 128.0;
    if (raster.bmode >= 5u) {
        return native_shaded(frag,b,rgba,previous,keep_alpha,keep_depth);
    } else if (raster.bmode == 4u) {
        ivec3 dst = ivec3(roundEven(destination_sample(frag,local,attachment).rgb * 255.0));
        ivec3 src = ivec3(r, g, bl);
        // As is the shaded GS value, not the clamped Vulkan blend factor.
        // Shift the signed difference before clamping the final RGB.
        levels = vec3(clamp(dst + (((src - dst) * a) >> uvec3(7u)), ivec3(0), ivec3(255)));
    } else if (raster.bmode != 0u) {
        int cf = ((raster.bfac == 1u)?(int(setups[b + 9u]&255u)):(a));  // the chip's factor, 0x80 = 1.0
        if (raster.bmode >= 2u) {
            // The forms Cs * C added to or taken from the target: the product is computed here as the chip does ((Cs * C) >> 7, taken from below or above) and the card only
            // adds it (its factors are one), so nothing is rounded by the card. A product over 255 saturates the same way frag the card.
            ivec3 m = ivec3(r & 255, g & 255, bl & 255) * cf + ivec3(((raster.bmode == 3u)?(127):(0)));
            levels = vec3(min(m >> uvec3(7u), ivec3(255)));
        } else if (cf > 0) {
            // The card's blender takes the colour and the factor frag 8 bits and rounds to nearest; the chip cuts down. The blend adds Cs * F (F = n / 255), so moving the colour
            // down by uintBitsToFloat(raster.rnd) / F levels (a whole number: the card keeps no fraction of it) moves the result down by about uintBitsToFloat(raster.rnd), just under half a step.
            precise float n = floor(float(min(cf, 128)) * 255.0 / 128.0 + 0.5);
            precise float fq = (((raster.binv!=0u))?(255.0 - n):(n)) / 255.0;
            if (fq > 0.0) {
                levels = clamp(floor(levels - uintBitsToFloat(raster.rnd) / fq + 0.5), vec3(0.0), vec3(255.0));
            }
        }
    }
    s.rgb = levels / 255.0;
    s.alpha = ((native_alpha_fail_depth)?(1.0):(float((a & 255) | (((flags & F_FBA) != 0u)?(128):(0))) / 255.0)); // FBA forces the stored alpha's top bit
    s.awrite = ((keep_alpha)?(0.0):(1.0));
    return s;
}

Shaded shade(RasterVertex frag) {
    return shade_screen(frag,false,vec4(0.0));
}

vec4 color(RasterVertex frag, Shaded s) {
    // the result_value alpha: the card's blend factor when the draw blends with the shape's alpha (the chip counts 0x80 as 1.0), else the alpha itself

    precise float out_a = s.alpha;
    if ((setups[setup_base(frag.si) + 40u] & 1u) != 0u && !(raster.alpha_only!=0u)) {
        out_a = s.factor;
    }
    return vec4(s.rgb, out_a);
}

float pc_world_depth(RasterVertex frag) {
    int delta=int(clamp(floor(frag.depth_delta),-16777216.0,16777216.0));
    uint z=uint(max(0,int(frag.world_depth_origin_plus_one)-1+delta));
    return sample_depth(min(z,setups[setup_base(frag.si)+23u]));
}

bool pc_coverage(uint alpha, uint b) {
    if ((setups[b]&F_ATE)==0u) { return true; }
    uint reference=setups[b+8u]&255u;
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

struct PcSource { vec4 color; float weight; };
PcSource pc_source_blend(ivec4 source, uint b) {
    uint alpha=uint(source.a)&255u;
    uint factor=(setups[b+7u]>>16u)&3u;
    int strength=128; // the RGB24 destination has opaque coverage
    if (factor==0u) { strength=source.a; }
    if (factor==2u) { strength=int(setups[b+9u]&255u); }
    precise float weight=float(strength)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    // Apply the source contribution before RGBA8 clamps fragment outputs.
    // Untextured tint may exceed 255 even with ordinary [0,1] opacity.
    if (raster.pc_premultiply==1u) { rgb*=weight; }
    if (raster.pc_premultiply==2u) { rgb*=1.0-weight; }
    if (raster.pc_premultiply>=3u) {
        // The signed product drops seven fractional bits before addition.
        // Reverse subtraction subtracts its ceiling from the attachment.
        int bias=((raster.pc_premultiply==4u)?(127):(0));
        rgb=vec3((source.rgb*strength+ivec3(bias))>>uvec3(7u))/255.0;
    }
    uint stored=alpha|(((setups[b]&F_FBA)!=0u)?(128u):(0u));
    return PcSource(vec4(rgb,float(stored)/255.0),weight);
}

PcSource pc_material_source(RasterVertex frag) {
    uint b=setup_base(frag.si);
    precise vec3 dsx=dFdxFine(frag.st);
    precise vec3 dsy=dFdyFine(frag.st);
    if (frag.line_info.x<0.0) { discard; }
    ivec4 source=shade_source(frag,b,dsx,dsy);
    bool accepted=pc_coverage(uint(source.a),b);
    if ((raster.pc_coverage==1u && !accepted) || (raster.pc_coverage==2u && accepted)) { discard; }
    if (raster.pc_coverage==3u && !accepted) { return PcSource(vec4(0.0),0.0); }
    return pc_source_blend(source,b);
}

vec4 pc_material_color(PcSource source) {
    precise vec4 rgba=source.color;
    if ((raster.pc_factor_alpha!=0u)) { rgba.a=source.weight; }
    return rgba;
}

