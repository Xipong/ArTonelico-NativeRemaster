// Both consumers address the same GS texel lattice. Raster material alpha
// gates use precise arithmetic; CT24 keeps its existing contraction policy.
vec4 decoded_tap(ivec2 xy, uint mip, ivec2 extent) {
    return roundEven(texelFetch(decoded_tex,clamp(xy,ivec2(0),extent-1),int(mip))*255.0);
}

vec4 decoded_exact_linear(uint mip, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, ivec2 extent) {
    AT1_DECODED_PRECISION vec2 center=uv-0.5;
    ivec2 cell=ivec2(floor(center));
    AT1_DECODED_PRECISION vec2 f=center-vec2(cell);
    int xa=wrap_coord(cell.x,size.x,mode.x,mn.x,mx.x);
    int xb=wrap_coord(cell.x+1,size.x,mode.x,mn.x,mx.x);
    int ya=wrap_coord(cell.y,size.y,mode.y,mn.y,mx.y);
    int yb=wrap_coord(cell.y+1,size.y,mode.y,mn.y,mx.y);
    AT1_DECODED_PRECISION vec4 a=decoded_tap(ivec2(xa,ya),mip,extent);
    AT1_DECODED_PRECISION vec4 c=decoded_tap(ivec2(xa,yb),mip,extent);
    AT1_DECODED_PRECISION vec4 top=a+(decoded_tap(ivec2(xb,ya),mip,extent)-a)*f.x;
    AT1_DECODED_PRECISION vec4 bottom=c+(decoded_tap(ivec2(xb,yb),mip,extent)-c)*f.x;
    return top+(bottom-top)*f.y;
}

vec4 decoded_linear(uint mip, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, bool exact) {
    ivec2 extent=textureSize(decoded_tex,int(mip));
    bvec2 region=equal(mode,uvec2(2));
    bool valid_region=(!region.x || (mn.x<=mx.x && mx.x<uint(size.x))) &&
                      (!region.y || (mn.y<=mx.y && mx.y<uint(size.y)));
    if(!exact && all(lessThan(mode,uvec2(3))) && valid_region && all(equal(extent,size))) {
        // Region clamp keeps both bilinear taps in the authored texel range.
        AT1_DECODED_PRECISION vec2 position=clamp(uv,mix(vec2(-1e30),vec2(mn)+0.5,region),
            mix(vec2(1e30),vec2(mx)+0.5,region));
        return textureLod(sampler2D(decoded_tex,decoded_sampler),position/vec2(size),float(mip))*255.0;
    }
    return decoded_exact_linear(mip,uv,size,mode,mn,mx,extent);
}
