#include "ct24_input.glsl"
layout(set=0,binding=4) uniform texture2D decoded_tex;
layout(set=0,binding=5) uniform sampler decoded_sampler;
int wrap_coord(int v,int size,uint m,uint mn,uint mx) {
    switch (m) {
    case 0u: return v & (size-1);
    case 1u: return clamp(v,0,size-1);
    case 2u: return clamp(v,int(mn),int(mx));
    default: return int((uint(v)&mn)|mx);
    }
}
ivec2 indexed_composite_cell(vec2 pos,uint b) {
    // Undo projection and placement at integer sample centres, before reflection.
    ivec2 p=2*ivec2(pos)+ivec2(1);
    int width=int(setups[b+46u]);
    uint xform=setups[b+47u],sampling=setups[b+41u],projection=setups[b+50u];
    int x;
    if(projection>1u) {
        float placement=xform==1u?0.0:uintBitsToFloat(xform);
        float target_x=float(p.x-width)*view.x/(2.0*float(width))-placement;
        x=int(floor(target_x/uintBitsToFloat(projection)+0.5*view.x));
    } else {
        bool wide=(xform&1u)!=0u;
        int shift=int(xform)>>1;
        int n=(wide?4*p.x-width:p.x)*int(view.x)-8*shift*width;
        int d=(wide?6:2)*width;
        x=(n<0?n-d+1:n)/d;
    }
    int y=p.y*int(view.y)/(2*int(view.z));
    ivec2 cell=ivec2((sampling&1024u)!=0u?-x:x,(sampling&8192u)!=0u?-y:y)
        +ivec2(setups[b+44u],setups[b+45u]);
    return cell/((sampling&16384u)!=0u?2:1);
}
vec4 decoded_tap(ivec2 p,ivec2 extent) {
    return roundEven(texelFetch(decoded_tex,clamp(p,ivec2(0),extent-1),0)*255.0);
}
vec4 decoded_linear(vec2 uv,ivec2 size,uvec2 mode,uvec2 mn,uvec2 mx) {
    ivec2 extent=textureSize(decoded_tex,0);
    bvec2 region=equal(mode,uvec2(2));
    bool valid_region=(!region.x||(mn.x<=mx.x&&mx.x<uint(size.x)))&&
                      (!region.y||(mn.y<=mx.y&&mx.y<uint(size.y)));
    if(all(lessThan(mode,uvec2(3)))&&valid_region&&all(equal(extent,size))) {
        vec2 position=clamp(uv,mix(vec2(-1e30),vec2(mn)+0.5,region),
                              mix(vec2(1e30),vec2(mx)+0.5,region));
        return textureLod(sampler2D(decoded_tex,decoded_sampler),position/vec2(size),0.0)*255.0;
    }
    vec2 center=uv-0.5;
    ivec2 cell=ivec2(floor(center));
    vec2 f=center-vec2(cell);
    int xa=wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x);
    int xb=wrap_coord(cell.x+1,size.x,mode.x,mn.x,mx.x);
    int ya=wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y);
    int yb=wrap_coord(cell.y+1,size.y,mode.y,mn.y,mx.y);
    vec4 a=decoded_tap(ivec2(xa,ya),extent),c=decoded_tap(ivec2(xa,yb),extent);
    vec4 top=a+(decoded_tap(ivec2(xb,ya),extent)-a)*f.x;
    vec4 bottom=c+(decoded_tap(ivec2(xb,yb),extent)-c)*f.x;
    return top+(bottom-top)*f.y;
}
ivec2 decoded_point_cell(uint b,uint source,vec2 uv,ivec2 size,uvec2 mode,uvec2 mn,uvec2 mx) {
    ivec2 xy=ivec2(floor(uv));
    if((source&64u)!=0u) xy=indexed_composite_cell(gl_FragCoord.xy,b);
    if((source&4u)!=0u) {
        uvec2 bounds=uvec2(setups[b+42u],setups[b+43u]);
        ivec2 low=(source&262144u)!=0u?ivec2(0):ivec2(bounds&65535u);
        ivec2 high=(source&262144u)!=0u?ivec2(0):ivec2(bounds>>16u);
        xy=clamp(xy,low,high);
    }
    return ivec2(wrap_coord(xy.x,size.x,mode.x,mn.x,mx.x),
                 wrap_coord(xy.y,size.y,mode.y,mn.y,mx.y));
}
struct SpriteAddress {
    uint source;
    ivec2 size;
    uvec2 mode,mn,mx;
    vec2 uv;
};
SpriteAddress address() {
    uint source=setups[setup+41u],descriptor=setups[setup+15u],wrap=setups[setup+7u]>>24u;
    uvec2 region=uvec2(setups[setup+18u],setups[setup+19u]);
    vec2 uv=fixed_uv/16.0;
    if((source&32u)!=0u) {
        uvec2 bound=uvec2(setups[setup+42u],setups[setup+43u]);
        uv=clamp(uv,vec2(bound&65535u)+0.5,vec2(bound>>16u)+0.5);
    }
    return SpriteAddress(source,ivec2(uvec2(1u)<<uvec2(descriptor&255u,descriptor>>8u)),
        uvec2(wrap&3u,(wrap>>2u)&3u),region&65535u,region>>16u,uv);
}
ivec2 point_cell(SpriteAddress a) {
    return decoded_point_cell(setup,a.source,a.uv,a.size,a.mode,a.mn,a.mx);
}
ivec4 ct24_sprite_rgba() {
    ivec4 tint=ivec4(sprite_color+0.001);
    if((setups[setup]&2u)==0u) return tint;
    SpriteAddress a=address();
    vec4 texel;
    if((setups[setup]&16384u)!=0u)
        texel=floor(clamp(decoded_linear(a.uv,a.size,a.mode,a.mn,a.mx)+0.5,vec4(0),vec4(255)));
    else texel=decoded_tap(point_cell(a),textureSize(decoded_tex,0));
    return clamp((ivec4(texel)*tint)>>7,ivec4(0),ivec4(255));
}
vec4 ct24_over(ivec4 rgba,vec3 destination) {
    ivec3 previous=ivec3(roundEven(destination*255.0));
    ivec3 rgb=(((rgba.rgb-previous)*rgba.a)>>7)+previous;
    return vec4(vec3(clamp(rgb,ivec3(0),ivec3(255))),float(rgba.a))/255.0;
}
vec4 ct24_source(ivec4 rgba,uint mode) {
    if(mode==5u&&rgba.a==0) discard;
    if(mode==3u) return vec4(vec3(min((rgba.rgb*rgba.a)>>7,ivec3(255))),float(rgba.a))/255.0;
    return vec4(rgba)/255.0;
}
uint ct24_depth() { return min(setups[setup+48u],setups[setup+23u]); }
