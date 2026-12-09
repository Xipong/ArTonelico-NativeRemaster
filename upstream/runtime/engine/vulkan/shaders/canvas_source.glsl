// Authored logical canvas coverage and exact integer alpha; shared by
// the direct and held-canvas capture stages, without duplicate source.
layout(std140,set=0,binding=2) uniform Params { uvec4 v[16]; } params;
layout(std430,set=0,binding=3) readonly buffer CanvasData { uint data[]; };
layout(std430,set=0,binding=6) readonly buffer GlyphCache { uint cache[]; };
layout(std430,set=1,binding=2) readonly buffer InkAtlas { uint ink_atlas[]; };
layout(rgba8,set=1,binding=0) uniform image2D pc_scene_color;

uint prm(uint i) {return params.v[i/4u][i%4u];}

bool native_ui_high_glyph() { return prm(13u) == 4u || prm(13u) == 6u; }
uint native_ui_glyph_at(uvec2 logical, uvec2 sub) {
    uint base = prm(6u);
    bool high = native_ui_high_glyph();
    uint side = (high ? 96u : 24u);
    uint tile = (high ? 5u : 4u) + ((logical.y / 16u) * data[base] + logical.x / 16u) * 2u;
    uint refs = data[base + tile];
    uint count = data[base + tile + 1u];
    uint density = prm(12u);
    uint alpha = 0u;
    for (uint i=0u; i<count; i+=1u) {
        uint q = base + data[base+1u] + data[base+refs+i] * 3u;
        uvec2 origin = uvec2(data[q], data[q+1u]) * density;
        uvec2 position = (logical*density + sub) * 24u;
        uint extent = 14u*24u*density;
        if (any(lessThan(position, origin)) || any(greaterThanEqual(position, origin + uvec2(extent)))) { continue; }
        uvec2 src = (position-origin) * side / extent;
        uint nibble = src.y*side + src.x;
        uint packed_word = data[base + data[base+2u] + data[q+2u]*(side*side/8u) + nibble/8u];
        uint a = ((packed_word >> ((nibble%8u)*4u)) & 15u) * data[base+3u] / 15u;
        alpha = max(alpha,a);
    }
    if (alpha == 0u) { return 0u; }
    return 0x00ffffffu | (alpha << 24u);
}

// Immutable text coverage uses the same four-sample_pos canvas and filtering as
// dense RGBA. Only its small placement/colour descriptors change on a redraw.
// Resolve integer alpha before selecting overlapping ink, exactly as the CPU
// painter does; multiplying a rounded alpha would change coverage and ties.
uint native_ui_ink_at(uvec2 sample_pos) {
    uint base=prm(6u);
    uint tile=4u+((sample_pos.y/64u)*data[base]+sample_pos.x/64u)*2u;
    uint refs=data[base+tile];
    uint count=data[base+tile+1u];
    uint pixel=0u;
    for(uint i=0u;i<count;i+=1u) {
        uint q=base+data[base+1u]+data[base+refs+i]*8u;
        ivec2 p=ivec2(sample_pos)-ivec2(uvec2(data[q],data[q+1u]));
        uvec2 size=uvec2(data[q+2u],data[q+3u]);
        if(any(lessThan(p,ivec2(0))) || any(greaterThanEqual(p,ivec2(size)))) {continue;}
        uint coverage=ink_atlas[data[q+4u]+uint(p.y)*size.x+uint(p.x)];
        uint rgba=data[q+6u];
        uint opacity=rgba>>24u;
        if(coverage==0u || opacity==0u) {continue;}
        uint rgb=rgba&0xffffffu;
        uint alpha=0u;
        uint mode=data[q+5u];
        if(mode==0u) {
            alpha=(coverage*opacity+7u)/15u;
        } else if(mode==2u) {
            alpha=(coverage*opacity+1105920u)/2211840u;
        } else {
            uint bound=coverage>>8u;
            uint fill=coverage&255u;
            if(bound==0u) {continue;}
            rgb=0u;
            for(uint shift=0u;shift<24u;shift+=8u) {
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


// Integrate each glyph directly on the 96-sample_pos source grid when the producer
// proved its ink bounds disjoint. Clip to each spatial tile so a glyph listed
// in two tiles contributes only the area owned by each tile.
float pc_scene_high_coverage(vec2 lo, vec2 hi) {
    uvec2 first = uvec2(floor(lo / 16.0));
    uvec2 end = uvec2(ceil(hi / 16.0));
    uint base = prm(6u);
    float atlas_scale = 96.0 / 14.0;
    float sum = 0.0;
    for (uint ty = first.y; ty < end.y; ty += 1u) {
        for (uint tx = first.x; tx < end.x; tx += 1u) {
            vec2 tile_origin = vec2(float(tx), float(ty)) * 16.0;
            vec2 tile_lo = max(lo, tile_origin);
            vec2 tile_hi = min(hi, tile_origin + 16.0);
            uint tile = 5u + (ty * data[base] + tx) * 2u;
            uint refs = data[base + tile];
            uint count = data[base + tile + 1u];
            for (uint i = 0u; i < count; i += 1u) {
                uint q = base + data[base + 1u] + data[base + refs + i] * 3u;
                vec2 origin = vec2(float(data[q]), float(data[q + 1u])) / 24.0;
                vec2 lower = clamp((tile_lo - origin) * atlas_scale, vec2(0.0), vec2(96.0));
                vec2 upper = clamp((tile_hi - origin) * atlas_scale, vec2(0.0), vec2(96.0));
                if (any(lessThanEqual(upper,lower))) { continue; }
                uvec2 begin = uvec2(floor(lower));
                uvec2 finish = uvec2(ceil(upper));
                uint ink = base + data[base + 2u] + data[q + 2u] * 1152u;
                for (uint sy = begin.y; sy < finish.y; sy += 1u) {
                    float wy = min(upper.y, float(sy + 1u)) - max(lower.y, float(sy));
                    for (uint sx = begin.x; sx < finish.x; sx += 1u) {
                        float wx = min(upper.x, float(sx + 1u)) - max(lower.x, float(sx));
                        uint nibble = sy * 96u + sx;
                        uint a = (data[ink + nibble / 8u] >> ((nibble % 8u) * 4u)) & 15u;
                        sum += float(a) * wx * wy;
                    }
                }
            }
        }
    }
    return sum * float(data[base + 3u]) / (15.0 * atlas_scale * atlas_scale);
}

// Native text instances refer directly to the resident alpha4 outline cache.
// Integration takes place on the authored 4x logical lattice before output
// filtering, exactly matching the former integer area/nearest/halo rules.
uint resident_ink_nibble(uint tile, int x, int y) {
    uint n = uint(y*96+x);
    return (cache[tile+n/8u] >> ((n%8u)*4u)) & 15u;
}
struct ResidentOutline {
    ivec2 origin; ivec2 cells; ivec2 first; ivec2 last; uint tile; uint color;
};
ResidentOutline resident_outline(uint q) {
    ivec2 origin = ivec2(int(data[q]),int(data[q+1u]));
    ivec2 cells = ivec2(int(data[q+2u]&65535u),int(data[q+2u]>>16u));
    uint color = data[q+3u];
    uint tile = data[q+4u];
    uint box = data[q+5u];
    ivec2 first = ivec2(int(box&255u),int((box>>8u)&255u));
    ivec2 last = ivec2(int((box>>16u)&255u),int(box>>24u));
    return ResidentOutline(origin,cells,first,last,tile,color);
}
uint resident_area_alpha(ResidentOutline g, ivec2 p) {
    ivec2 lo = max(p*384-g.origin,g.first*g.cells);
    ivec2 hi = min((p+ivec2(1))*384-g.origin,g.last*g.cells);
    if (any(lessThanEqual(hi,lo))) {return 0u;}
    ivec2 begin=lo/g.cells;
    ivec2 end=(hi+g.cells-ivec2(1))/g.cells;
    // Most admitted text sizes cover at most two atlas texels per axis.
    // Partition the clipped footprint at the first cell boundary; the
    // opposite weights become zero when both edges are in the same texel.
    if (all(lessThanEqual(end-begin,ivec2(2)))) {
        ivec2 last=end-ivec2(1);
        if (all(equal(last,begin))) {
            ivec2 weight=hi-lo;
            uint coverage=resident_ink_nibble(g.tile,begin.x,begin.y)*uint(weight.x*weight.y);
            return (coverage*(g.color>>24u)+1105920u)/2211840u;
        }
        ivec2 first_weight=min(hi,(begin+ivec2(1))*g.cells)-lo;
        ivec2 second_weight=hi-lo-first_weight;
        uint top=resident_ink_nibble(g.tile,begin.x,begin.y)*uint(first_weight.x)
              + resident_ink_nibble(g.tile,last.x,begin.y)*uint(second_weight.x);
        uint bottom=resident_ink_nibble(g.tile,begin.x,last.y)*uint(first_weight.x)
                 + resident_ink_nibble(g.tile,last.x,last.y)*uint(second_weight.x);
        uint coverage=top*uint(first_weight.y)+bottom*uint(second_weight.y);
        return (coverage*(g.color>>24u)+1105920u)/2211840u;
    }
    uint coverage=0u;
    for(int sy=begin.y;sy<end.y;sy+=1) {
        int wy=min(hi.y,(sy+1)*g.cells.y)-max(lo.y,sy*g.cells.y);
        for(int sx=begin.x;sx<end.x;sx+=1) {
            int wx=min(hi.x,(sx+1)*g.cells.x)-max(lo.x,sx*g.cells.x);
            coverage+=resident_ink_nibble(g.tile,sx,sy)*uint(wx*wy);
        }
    }
    return (coverage*(g.color>>24u)+1105920u)/2211840u;
}
uint resident_ink_fill(ivec2 p) {
    if (any(lessThan(p,ivec2(0))) ||
        any(greaterThanEqual(p,ivec2(int(prm(4u))*4,int(prm(5u))*4)))) { return 0u; }
    uint base = prm(6u);
    uint kind = data[base+2u];
    uint opacity = (kind==2u ? 128u : data[base+3u]);
    uint bin = 4u+(uint(p.y)/64u*data[base]+uint(p.x)/64u)*2u;
    uint refs = data[base+bin];
    uint count = data[base+bin+1u];
    uint pixel = 0u;
    for (uint i=0u; i<count; i+=1u) {
        uint q = base+data[base+1u]+data[base+refs+i]*7u;
        ResidentOutline g=resident_outline(q);
        uint alpha = 0u;
        if (kind==0u) {
            alpha=resident_area_alpha(g,p);
            if(alpha!=0u && alpha>=pixel>>24u) {
                pixel=(g.color&0xffffffu)|(alpha<<24u);
            }
        } else {
            ivec2 center=p*384+ivec2(192)-g.origin;
            if(any(lessThan(center,g.first*g.cells))||any(greaterThanEqual(center,g.last*g.cells))){continue;}
            ivec2 at=center/g.cells;
            uint a=resident_ink_nibble(g.tile,at.x,at.y);
            if(a!=0u) {
                alpha=(a*opacity+7u)/15u;
                pixel=max(pixel,(g.color&0xffffffu)|(alpha<<24u));
            }
        }
    }
    return pixel;
}
uint resident_ink_at(uvec2 p) {
    ivec2 point=ivec2(p);
    uint fill=resident_ink_fill(point);
    uint base=prm(6u);
    if(data[base+2u]!=2u){return fill;}
    uint a=fill>>24u;
    uint bound=a;
    for(int dy=-4;dy<=4;dy+=4) {
        for(int dx=-4;dx<=4;dx+=4) {
            if(dx==0 && dy==0){continue;}
            bound=max(bound,resident_ink_fill(point+ivec2(dx,dy))>>24u);
        }
    }
    if(bound==0u){return 0u;}
    uint alpha=(bound*data[base+3u]+64u)/128u;
    if(alpha==0u){return 0u;}
    uvec3 rgb=uvec3(fill&255u,(fill>>8u)&255u,(fill>>16u)&255u);
    uvec3 mixed_rgb=(rgb*a+uvec3(255u*(bound-a)+bound/2u))/bound;
    return mixed_rgb.x|(mixed_rgb.y<<8u)|(mixed_rgb.z<<16u)|(alpha<<24u);
}

// The font atlas and a few rectangles are one native canvas. Sample the
// chrome from its logical bands and preserve subpixel filtering for the ink.
uvec4 canvas_panel(uvec4 ink, vec2 center) {
    uint chrome=prm(28u);
    if (chrome==0u) { return ink; }
    uint base=prm(6u);
    uvec2 at=uvec2(center);
    uint bin=base+chrome+at.y/16u*2u;
    uint background=0u;
    for (uint index=data[bin];index<data[bin+1u];index+=3u) {
        uint a=data[base+index];
        uint b=data[base+index+1u];
        if (any(lessThan(at,uvec2(a&65535u,a>>16u))) || any(greaterThanEqual(at,uvec2(b&65535u,b>>16u)))) { continue; }
        background=data[base+index+2u];
        break;
    }
    uint under=(background>>24u)*(128u-ink.a);
    uint coverage=ink.a*128u+under;
    if (coverage==0u) { return uvec4(0u); }
    uvec3 rgb=uvec3(background&255u,(background>>8u)&255u,(background>>16u)&255u);
    return uvec4((ink.rgb*(ink.a*128u)+rgb*under+coverage/2u)/coverage,
                     (coverage*prm(29u)+8192u)/16384u);
}

uvec4 pc_scene_canvas_source(uvec2 sample_pos) {
    uint mode = prm(13u);
    uint projection = prm(23u);
    // Source and canonical canvases share their unmodified coordinates.
    // Only this native target integrates the wider horizontal view.
    vec2 origin = vec2(float(int((prm(27u)!=0u ? prm(25u) : prm(2u)))),
                          float((prm(27u)!=0u ? prm(26u) : prm(3u))));
    vec2 source_extent = vec2(float(prm(17u)), float(prm(18u)));
    float inverse_x = (projection == 1u ? 4.0/3.0 : 1.0);
    vec2 inverse_scale = source_extent / vec2(imageSize(pc_scene_color)) * vec2(inverse_x, 1.0);
    vec2 source_left = vec2((projection == 1u ? -source_extent.x/6.0 : 0.0), 0.0);
    if (projection > 1u) {
        float xs = uintBitsToFloat(projection);
        inverse_scale.x /= xs;
        source_left.x = -0.5 * (1.0-xs) * source_extent.x / xs;
    }
    uint width = prm(4u);
    vec2 extent = vec2(float(width), float(prm(5u)));
    vec2 lo = clamp(vec2(sample_pos) * inverse_scale + source_left - origin, vec2(0.0), extent);
    vec2 hi = clamp(vec2(sample_pos + 1u) * inverse_scale + source_left - origin, vec2(0.0), extent);
    if (any(lessThanEqual(hi,lo))) { return uvec4(0u); }
    float pixel_area = inverse_scale.x * inverse_scale.y;
    vec2 center=(lo+hi)*0.5;
    if (mode == 6u) {
        uint a = uint(clamp(floor(pc_scene_high_coverage(lo, hi) / pixel_area + 0.5), 0.0, 128.0));
        return canvas_panel(uvec4(255u,255u,255u,a),center);
    }

    uint density = prm(12u);
    vec2 lower = lo * float(density);
    vec2 upper = hi * float(density);
    uvec2 begin = uvec2(floor(lower));
    uvec2 finish = uvec2(ceil(upper));
    // An output pixel often sees a single spatial bin. Its ordered
    // glyph list is then the same for every supersample of area ink.
    bool single_area=false;
    ResidentOutline outline;
    if (mode==9u && all(equal(begin/64u,(finish-1u)/64u))) {
        uint base=prm(6u);
        if (data[base+2u]==0u) {
            uint bin=base+4u+(begin.y/64u*data[base]+begin.x/64u)*2u;
            uint count=data[bin+1u];
            if (count==0u) { return canvas_panel(uvec4(0u),center); }
            if (count==1u) {
                uint q=base+data[base+1u]+data[base+data[bin]]*7u;
                outline=resident_outline(q);
                single_area=true;
                if (any(lessThanEqual(ivec2(finish)*384,outline.origin+outline.first*outline.cells)) ||
                    any(greaterThanEqual(ivec2(begin)*384,outline.origin+outline.last*outline.cells))) {
                    return canvas_panel(uvec4(0u),center);
                }
            }
        }
    }
    vec3 rgb = vec3(0.0);
    float alpha = 0.0;
    for (uint sy = begin.y; sy < finish.y; sy += 1u) {
        float wy = min(upper.y, float(sy + 1u)) - max(lower.y, float(sy));
        for (uint sx = begin.x; sx < finish.x; sx += 1u) {
            float wx = min(upper.x, float(sx + 1u)) - max(lower.x, float(sx));
            uvec2 p = uvec2(sx, sy);
            uint src;
            if (single_area) {
                src=(outline.color&0xffffffu)|(resident_area_alpha(outline,ivec2(p))<<24u);
            } else if (mode == 9u) {
                src = resident_ink_at(p);
            } else if (mode == 8u) {
                src = native_ui_ink_at(p);
            } else if (mode >= 2u) {
                src = native_ui_glyph_at(p / density, p % density);
            } else {
                src = data[prm(6u) + sy * width * density + sx];
                if (mode == 1u) {
                    // The catalog stores unmodulated RGBA. Round and saturate each
                    // texel in the source 0..128 domain before area filtering.
                    const uvec4 shifts=uvec4(0u,8u,16u,24u);
                    uvec4 value=(uvec4(src)>>shifts)&255u;
                    uvec4 tint=(uvec4(prm(30u))>>shifts)&255u;
                    value=min(value*tint/128u,uvec4(255u));
                    src=value.r|(value.g<<8u)|(value.b<<16u)|(value.a<<24u);
                }
            }
            float a = float(src >> 24u) * wx * wy;
            alpha += a;
            rgb += vec3(float(src & 255u), float((src >> 8u) & 255u), float((src >> 16u) & 255u)) * a;
        }
    }
    uint a = uint(clamp(floor(alpha / (pixel_area * float(density * density)) + 0.5), 0.0, 128.0));
    if (a == 0u) { return canvas_panel(uvec4(0u),center); }
    uvec3 ink=uvec3(clamp(floor(rgb / alpha + 0.5),vec3(0.0),vec3(255.0)));
    return canvas_panel(uvec4(ink,a),center);
}

