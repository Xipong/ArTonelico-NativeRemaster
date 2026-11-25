// Native window coordinates -> physical samples. HUD uses the retained scene
// aperture supplied by the encoder, independently of GS and render percent.
struct Surface { physical: vec2<f32>, logical: vec2<f32> };
struct Draw { bounds: vec4<f32>, rgba: u32, side: u32, offset: u32, height: u32, uv: vec4<f32> };
@group(0) @binding(0) var<uniform> surface: Surface;
@group(0) @binding(1) var<storage,read> draws: array<Draw>;
@group(0) @binding(2) var<storage,read> atlas: array<u32>;
struct Vertex { @builtin(position) position: vec4<f32>, @location(0) @interpolate(flat) index: u32 };
// firstInstance ABI: 12-bit draw index, 15-bit centered trim, Y-axis flag.
// Offset/scale are in physical units. Keep the half-open scene's integer
// asymmetry: any odd pixel removed horizontally comes from the right.
fn aperture(instance: u32, side: u32) -> vec3<f32> {
    let trim=(instance>>12u)&32767u;
    // Image-side bits 28..29: right=0 (original ABI), center=1, left=2.
    // The ordinary glyph/fill words also decode to their original right fit.
    let anchor=1.0-0.5*f32((side>>28u)&3u);
    if((instance&(1u<<27u))!=0u) {
        let scale=(surface.physical.y-f32(trim))/surface.physical.y;
        return vec3<f32>(anchor*surface.physical.x*(1.0-scale),f32(trim/2u),scale);
    }
    return vec3<f32>(f32(trim/2u)-anchor*f32(trim),0.0,1.0);
}
@vertex fn vs(@builtin(vertex_index) vertex: u32,@builtin(instance_index) instance: u32) -> Vertex {
    let corners=array<vec2<f32>,6>(vec2<f32>(0,0),vec2<f32>(1,0),vec2<f32>(0,1),
                                 vec2<f32>(0,1),vec2<f32>(1,0),vec2<f32>(1,1));
    let d=draws[instance&4095u];
    let fit=aperture(instance,d.side);
    let scale=surface.physical/surface.logical*fit.z;
    // Expand only the raster quad. Fragment coverage keeps its original edge;
    // otherwise a partly covered pixel whose centre lies outside is discarded.
    let lo=floor(d.bounds.xy*scale+fit.xy);
    let hi=ceil(d.bounds.zw*scale+fit.xy);
    let p=mix(lo,hi,corners[vertex])/surface.physical;
    var out: Vertex;
    out.position=vec4<f32>(p.x*2.0-1.0,1.0-p.y*2.0,0.0,1.0);out.index=instance;
    return out;
}
@fragment fn fs(@builtin(position) at: vec4<f32>,@location(0) @interpolate(flat) index: u32) -> @location(0) vec4<f32> {
    let d=draws[index&4095u];
    let fit=aperture(index,d.side);
    let step=surface.logical/(surface.physical*fit.z);
    let pixel_lo=(floor(at.xy)-fit.xy)*step;
    let pixel_hi=pixel_lo+step;
    let lo=max(pixel_lo,d.bounds.xy);let hi=min(pixel_hi,d.bounds.zw);
    if(any(hi<=lo)) { return vec4<f32>(0.0); }
    let color=unpack4x8unorm(d.rgba);
    let area=step.x*step.y;
    if(d.side==0u) { return vec4<f32>(color.rgb,color.a*(hi.x-lo.x)*(hi.y-lo.y)/area); }
    let image=(d.side&0x80000000u)!=0u;
    let size=vec2<f32>(f32(d.side&0x0fffffffu),f32(select(d.side,d.height,image)));
    let source_scale=(d.uv.zw-d.uv.xy)/(d.bounds.zw-d.bounds.xy);
    if(image && (d.side&0x40000000u)!=0u) {
        // GS-admitted artwork keeps its explicit source-centre/half-texel
        // endpoints. Clipping affects edge coverage, never the UV mapping.
        let centre=clamp(pixel_lo+step*0.5,d.bounds.xy,d.bounds.zw);
        // Divide before applying the UV span: exact midpoint UVs remain exact
        // even at fractional display scales (the reciprocal path can undershoot
        // an integer texel at an otherwise exact .5 interpolation point).
        let t=(centre-d.bounds.xy)/(d.bounds.zw-d.bounds.xy);
        let sample=clamp(d.uv.xy+(d.uv.zw-d.uv.xy)*t,vec2<f32>(0.0),size);
        let xy=min(vec2<u32>(floor(sample)),vec2<u32>(size)-vec2<u32>(1u));
        let pixel=unpack4x8unorm(atlas[d.offset+xy.y*u32(size.x)+xy.x]);
        return vec4<f32>(pixel.rgb*color.rgb,pixel.a*color.a*(hi.x-lo.x)*(hi.y-lo.y)/area);
    }
    let first=(lo-d.bounds.xy)*source_scale+d.uv.xy;
    let last=(hi-d.bounds.xy)*source_scale+d.uv.xy;
    let lower=clamp(min(first,last),vec2<f32>(0.0),size);
    let upper=clamp(max(first,last),vec2<f32>(0.0),size);
    let begin=vec2<u32>(floor(lower));let end=vec2<u32>(ceil(upper));
    var alpha=0.0;var rgb=vec3<f32>(0.0);
    for(var y=begin.y;y<end.y;y+=1u) {
        let wy=min(upper.y,f32(y+1u))-max(lower.y,f32(y));
        for(var x=begin.x;x<end.x;x+=1u) {
            let wx=min(upper.x,f32(x+1u))-max(lower.x,f32(x));
            let i=y*u32(size.x)+x;
            if(image) {
                let pixel=unpack4x8unorm(atlas[d.offset+i]);let a=pixel.a*wx*wy;
                alpha+=a;rgb+=pixel.rgb*a;
            } else {
                let a=f32((atlas[d.offset+i/8u]>>((i%8u)*4u))&15u)/15.0;
                alpha+=a*wx*wy;
            }
        }
    }
    if(alpha==0.0) {return vec4<f32>(0.0);}
    let ink=select(vec3<f32>(1.0),rgb/alpha,image);
    return vec4<f32>(ink*color.rgb,color.a*alpha/(area*abs(source_scale.x*source_scale.y)));
}
