#ifndef AT1_SIMPLE_FIELD_SURFACE
#define AT1_SIMPLE_FIELD_SURFACE false
#endif
#ifndef PARTICLE_VERTEX
#define PARTICLE_VERTEX false
#endif
#ifndef FIELD_VERTEX
#define FIELD_VERTEX false
#endif
#ifndef QMAP_BILLBOARD
#define QMAP_BILLBOARD false
#endif
#include "world_model.glsl"
#ifndef AT1_MODEL_TRIANGLES
#define AT1_MODEL_TRIANGLES AT1_RIGID_MODEL_TRIANGLES
#endif
#include "raster_parameters.glsl"
#include "raster_vertex_output.glsl"

layout(std430,set=0,binding=0) readonly buffer Setups { uint setups[]; };
const uint MATERIAL_AF=0x80000000u;
const uint TRUNCATE_TEST_ALPHA=0x40000000u;
const uint WORLD_SETUP_WORDS=0x20000000u;
const uint F_FST=16u;
const uint F_ATE=64u;
uint world_setup_base;

struct VIn { vec2 pos; float z; vec4 col; vec3 st; float fog; uint si; };
VIn empty_input() { return VIn(vec2(0),0.0,vec4(0),vec3(0),0.0,0u); }
RasterVertex empty_raster_vertex() {
    return RasterVertex(vec4(0),vec4(0),vec3(0),0.0,0u,0.0,0u,0u,
        vec4(0),vec4(0),vec4(0),vec4(0),vec4(0),vec4(0),vec4(0));
}
RasterVertex vertex_in_rect(VIn v,float clip_z,vec2 size) {
    RasterVertex result=empty_raster_vertex();
    precise vec2 p=v.pos/size;
    result.pos=vec4(p.x*2.0-1.0,1.0-p.y*2.0,clip_z,1.0);
    result.col=v.col;result.st=v.st;result.fog=v.fog;result.si=v.si;result.depth_delta=v.z;
    return result;
}
#ifdef AT1_INTERLOCK_DEPTH
float interlock_depth_bound(uint maximum) {
    // The ordered fragment clamps every source code to Z16. Keep the
    // existing 32-code raster margin; the exact comparison stays in storage.
    return (float(min(maximum,65535u))+32.0)*(1.0/16777216.0);
}
#endif
vec4 unpack_source_color(uint c) {
    return vec4(uvec4(c&255u,(c>>8u)&255u,(c>>16u)&255u,c>>24u));
}
struct WorldIndex { uint source; };
struct WorldVertexResult { vec4 clip; vec3 stq; vec4 color; float fog; };

vec4 particle_clip(vec4 local) {
    uint corner=(local.x>0.0?1u:0u) | (local.y>0.0?2u:0u);
    return world_view.billboard[corner];
}

bool world_has_model() {
#ifdef MODEL_VERTEX
    return true;
#else
    if (FIELD_VERTEX || PARTICLE_VERTEX) { return false; }
    if(raster.world_path==4u) {return world_model.info.y!=0u;}
    return (raster.world_path&1u)!=0u;
#endif
}

bool world_is_particle() {
#ifdef MODEL_VERTEX
    return false;
#else
    if (PARTICLE_VERTEX) { return true; }
    if (FIELD_VERTEX) { return false; }
    if(raster.world_path==4u) {return (uint(world_view.xy_kind.z)&4u)!=0u;}
    return (raster.world_path&2u)!=0u;
#endif
}

mat4 qmap_chart;

// All corners of a primitive use one sampled pose. Preserve the shader's
// original matrix grouping when projecting the source and its neighbors.
mat4 world_field_chart;
bool separate_field_model;
void prepare_field_chart() {
    separate_field_model=(uint(world_view.xy_kind.z)&1u)==0u || world_view.floor_info.y!=0u;
    world_field_chart=world_field_projection();
}
vec4 world_clip(vec4 local) {
    if(world_is_particle()) {return particle_clip(local);}
    if(QMAP_BILLBOARD) {return model_product(qmap_chart,model_product(world_view.model,local));}
    precise vec4 source=local;
    if (separate_field_model) source=model_product(world_view.model,local);
    return model_product(world_field_chart,source);
}

vec4 world_unskinned_clip(uint index) {
    precise vec4 local=world_local_vec4(index*4u);
    if(world_has_model()) {
        return model_product(world_rigid_chart,vec4(local.xyz,1.0));
    }
    return world_clip(local);
}

// Non-model triangle neighbors only contribute clip Z/W (near-plane test,
// native depth origin and flat-depth proof). Keep the exact multiply/add
// grouping of model_product while omitting its unused final X/Y rows.
vec2 world_product_zw(mat4 matrix, vec4 value) {
    precise vec2 sum=matrix[0].zw*value.x;
    sum=sum+matrix[1].zw*value.y;
    sum=sum+matrix[2].zw*value.z;
    sum=sum+matrix[3].zw*value.w;
    return sum;
}
vec4 world_field_neighbor_depth(uint index) {
    precise vec4 local=world_local_vec4(index*4u);
    if(QMAP_BILLBOARD)
        return vec4(0.0,0.0,world_product_zw(qmap_chart,model_product(world_view.model,local)));
    precise vec4 source=local;
    if(separate_field_model) source=model_product(world_view.model,local);
    return vec4(0.0,0.0,world_product_zw(world_field_chart,source));
}

// The covered field only consumes the neighbors' Z/W. The identity model
// and unit local W are certified with the immutable pose and geometry. Test
// the composed, sampled chart's bits so tilted axes and subnormal cross
// terms keep their source projection. Positive normal W also preserves the
// exact native-depth conversion for either sign of a zero Z.
bool qmap_axial_depth() {
    if(!QMAP_BILLBOARD || (uint(world_view.xy_kind.z)&8u)==0u) {return false;}
    uvec4 axes=floatBitsToUint(vec4(qmap_chart[0].zw,qmap_chart[1].zw));
    uint w=floatBitsToUint(qmap_chart[3].w);
    return all(equal(axes & uvec4(0x7fffffffu),uvec4(0))) &&
        (floatBitsToUint(qmap_chart[2].w)&0x7fffffffu)==0u &&
        w>=0x00800000u && w<0x7f800000u &&
        !isinf(qmap_chart[2].z) && !isnan(qmap_chart[2].z) &&
        !isinf(qmap_chart[3].z) && !isnan(qmap_chart[3].z);
}
vec4 qmap_neighbor_depth(uint index) {
    precise float local_z=uintBitsToFloat(world_local_word(index*4u+2u));
    precise float z=qmap_chart[2].z*local_z;
    z=z+qmap_chart[3].z;
    return vec4(0.0,0.0,z,qmap_chart[3].w);
}

vec4 world_primitive_origin(uint index) {
    if(AT1_RIGID_MODEL_TRIANGLES || UNLIT_MODEL || !world_has_model() || world_model.info.x!=5u) {return world_unskinned_clip(index);}
    uint count=world_view.source_count;
    uint at=index*4u;
    precise vec4 local=world_local_vec4(at);
    precise float normal_w=uintBitsToFloat(world_local_word(count*4u+at+3u));
    precise vec4 stq=world_local_vec4(count*12u+at);
    precise vec4 weights=vec4(local.w,normal_w,stq.zw);
    precise float remaining=1.0-(((weights.x+weights.y)+weights.z)+weights.w);
    precise mat4 blend=model_skin_matrix(weights,world_model);
    precise vec4 point=model_skin_position(vec4(local.xyz,1.0),world_view.model,blend,remaining);
    return model_product(world_model.camera,point);
}

bool world_uniform_rgba() {
    return QMAP_BILLBOARD && (uint(world_view.xy_kind.z)&16u)!=0u;
}

// Floor clipping creates new edge vertices. Project their interpolated
// STQ exactly like the untouched field vertices on the neighboring fan.
vec3 field_texcoord(vec4 source, float w) {
    precise vec2 uv=source.xy*world_view.uv_transform.xy+world_view.uv_transform.zw;
    if((setups[world_setup_base]&F_FST)!=0u) return vec3(uv*16.0,1.0);
    precise float inverse=model_reciprocal(trunc(w));
    return vec3(uv*inverse,source.z*inverse);
}

WorldVertexResult world_vertex(uint index, uint color_index) {
    WorldVertexResult result;
    if(world_has_model()) {
        ModelResult source=world_model_vertex(index,color_index);
        result=WorldVertexResult(source.clip,source.stq,source.color*255.0,source.fog*255.0);
        result.stq=vec3(result.stq.xy*world_view.uv_transform.xy+world_view.uv_transform.zw*result.stq.z,result.stq.z);
    } else {
        uint count=world_view.source_count;
        result.clip=world_clip(world_local_vec4(index*4u));
        uint color=world_view.floor_info.z;
        if(!world_uniform_rgba()) {color=world_local_word(count*16u+color_index);}
        result.color=unpack_source_color(color);
        result.fog=uintBitsToFloat(world_local_word(count*17u+index));
        precise vec4 source=world_local_vec4(count*12u+index*4u);
        result.stq=field_texcoord(source,result.clip.w);
    }
    result.color*=world_view.tint;
    result.fog*=world_view.parameters.x;
    return result;
}

float world_vertex_alpha(uint index) {
    uint count=world_view.source_count;
    precise float alpha=float(world_local_word(count*16u+index)>>24u);
    if(world_has_model()) {
        // Alpha does not need the position, lighting, fog or texture chart.
        uint program=world_model.info.x;
        if(!UNLIT_MODEL && (program==3u || program==4u)) {
            alpha=world_model.coefficients[0].w;
        } else {
            alpha=uintBitsToFloat(world_local_word(count*8u+index*4u+3u));
            if(program==9u || program==10u) {alpha*=world_model.color.w;}
        }
        precise float stored=float(model_fixed(alpha,0u)&255u)/255.0;
        alpha=stored*255.0;
    }
    return alpha*world_view.tint.a;
}

uint world_depth(float clip_z, float inverse_w) {
    precise float z=clip_z*inverse_w;
    bool modeled=world_has_model();
    if(modeled || world_is_particle()) {
        // The HiP background guard can extend past the depth projection.
        // Keep that geometry at the far end of the native depth range.
        precise float depth=(modeled?max(z,0.0):z);
        return (model_fixed(depth,4u)>>4u)&16777215u;
    }
    return uint(clamp(z,0.0,16777215.0));
}

uint world_depth(vec4 clip) { return world_depth(clip.z,model_reciprocal(clip.w)); }

// Affine field triangles can describe the same plane with different
// vertex spacing. Quantizing the endpoints makes their GEQUAL order
// alternate across scanlines. Carry the fraction to the fragment's floor
// regardless of tessellation. Keep the integer path for perspective.
float field_depth_delta(float clip_z,float inverse_w,uint vertex_z,uint origin,
                        vec4 first,vec4 second,vec4 third) {
    if(first.w>0.0 && first.w==second.w && first.w==third.w &&
       (first.z!=second.z || first.z!=third.z)) {
        precise float z=clamp(clip_z*inverse_w,0.0,16777215.0);
        return z-float(origin);
    }
    return float(int(vertex_z)-int(origin));
}

bool world_model_inside(vec2 screen, float w) {
    precise vec3 test=vec3((screen-vec2(2048.0))*world_model.clip.xy,world_model.clip.z-w);
    precise vec3 limit=vec3(abs(world_model.clip.w));
    return all(lessThanEqual(abs(test),limit));
}

bool projected_model_visible(uint flags,uint program,vec3 w,vec2 p,vec2 q,vec2 r) {
    uint kind=flags&7u;
    if(!world_model_inside(p,w.x) || !world_model_inside(q,w.y) || !world_model_inside(r,w.z)) {return false;}
    if(kind>=3u && (program==1u || program==2u || program==3u || program==6u || program==9u)) {
        precise float area=(q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x);
        if((flags&256u)!=0u) {area=-area;}
        if(area<0.0) {return false;}
    }
    return true;
}

// The native mesh carries source vertices in authored order. Their topology
// determines the provoking vertex and strip winding in every material pass.
uvec3 world_primitive_indices(uint topology,uint ordinal) {
    if(topology==0u) return uvec3(ordinal);
    if(topology==1u || topology==2u || topology==6u) {
        uint first=topology==2u ? ordinal : ordinal*2u;
        return uvec3(first,first+1u,first+1u);
    }
    uint first=topology==3u ? ordinal*3u : ordinal;
    return uvec3(topology==5u ? 0u : first,first+1u,first+2u);
}

uint world_mesh_metadata() {
    return world_view.source_count*18u;
}

uint preceding_model_vertex(uint source,uint distance) {
    if(source>=distance) return source-distance;
    uint guards=world_local_word(world_mesh_metadata());
    uint index=distance-source-1u;
    return index<(guards&3u) ? (guards>>2u)+index : source;
}

bool world_model_visible(uint flags,uint third_index,vec4 first, vec4 second, vec4 third) {
    uint program=world_model.info.x;
    if(!UNLIT_MODEL && (program==0u || program==5u)) {return true;}
    uint kind=flags&7u;
    precise vec4 a=first;precise vec4 b=second;
    if(!AT1_RIGID_MODEL_TRIANGLES && !UNLIT_MODEL && program==4u) {
        // This source program keeps its three-vertex clip history even
        // across descriptor boundaries and for points, lines and sprites.
        a=world_unskinned_clip(preceding_model_vertex(third_index,2u));
        b=world_unskinned_clip(preceding_model_vertex(third_index,1u));
    } else if(!AT1_MODEL_TRIANGLES && kind==6u) {
        a=world_unskinned_clip(0u);b=first;
    }
    precise vec2 p=a.xy*model_reciprocal(a.w);
    precise vec2 q=b.xy*model_reciprocal(b.w);
    precise vec2 r=third.xy*model_reciprocal(third.w);
    return projected_model_visible(flags,program,vec3(a.w,b.w,third.w),p,q,r);
}

vec2 world_logical_xy(vec2 clip_xy, float inverse_w) {
    precise vec2 gs=clip_xy*inverse_w;
    precise vec2 fixed_xy=trunc(gs*16.0);
    if(world_has_model() || world_is_particle()) {
        uvec2 integer=uvec2(model_fixed(gs.x,4u),model_fixed(gs.y,4u));
        fixed_xy=vec2(integer&uvec2(65535u));
    }
    return (fixed_xy-world_view.xy_kind.xy)/16.0;
}

vec2 world_logical_xy(vec4 clip) { return world_logical_xy(clip.xy,model_reciprocal(clip.w)); }

vec2 world_xy(vec4 clip) {return world_aperture(world_logical_xy(clip));}

vec3 world_reflected_xy(vec4 clip) {
    precise vec4 p0=world_clip(world_local_vec4(0u));
    precise vec4 p1=world_clip(world_local_vec4(4u));
    precise vec4 p2=world_clip(world_local_vec4(8u));
    precise vec4 p3=world_clip(world_local_vec4(12u));
    if(!all(greaterThan(vec4(p0.w,p1.w,p2.w,p3.w),vec4(0.0)))) {return vec3(0.0);}
    // Use the very same snapped chart as the authored fan. Reflecting
    // independently rounded coordinates can open a seam at the shared edge.
    precise vec2 a=world_logical_xy(p0);precise vec2 b=world_logical_xy(p1);
    precise vec2 c=world_logical_xy(p2);precise vec2 d=world_logical_xy(p3);
    precise float width=world_view.rect.x;
    precise float apron=width*0.5*(1.0/world_view.rect.w-1.0);
    bool right=world_view.parameters.z==2.0;
    // The source-authenticated edge must be outside the classic image and
    // inside the actual wide aperture. A short reflection still contributes
    // valid coverage; do not throw away the entire slice when it cannot
    // reach the outer edge. No stretch or additional reflection is emitted.
    bool continuation=right ? b.x>=width && b.x<width+apron : a.x<=0.0 && a.x> -apron;
    precise float origin=world_view.xy_kind.x/16.0;
    bool valid=continuation && a.x>= -origin && b.x<=65535.0/16.0-origin &&
        a.x<b.x && c.x==b.x && d.x==a.x && a.y==b.y && c.y==d.y && a.y<d.y;
    if(!valid) {return vec3(0.0);}
    precise vec2 raw=world_logical_xy(clip);
    precise float edge=right ? b.x : a.x;
    precise vec2 xy=world_aperture(vec2(2.0*edge-raw.x,raw.y));
    return vec3(xy,1.0);
}

RasterVertex world_discrete_vertex(uint corner_index,uint flags,uint third_index,float clip_z, WorldVertexResult first, WorldVertexResult b) {
    WorldVertexResult a=first;
    if((setups[world_setup_base]&1u)==0u) {a.color=b.color;}
    precise vec2 start=world_logical_xy(a.clip);
    precise vec2 end=world_logical_xy(b.clip);
    bool point=world_view.xy_kind.w==3.0;
    if(point) {start=trunc(start);end=start;}
    precise float steps=trunc(max(abs(end.x-start.x),abs(end.y-start.y)));
    precise vec2 low=floor(min(start,end))-vec2(1.0);
    precise vec2 high=ceil(max(start,end))+vec2(2.0);
    if(point) {low=start;high=start+vec2(1.0);}
    bvec2 upper=notEqual(uvec2(corner_index)&uvec2(1u,2u),uvec2(0u));
    VIn pose=empty_input();
    pose.pos=world_aperture(mix(low,high,upper));
    if(point) {
        // Cover one raster subpixel beyond each edge so rounding cannot
        // reject a sample before discrete_fragment tests its exact center.
        vec2 pixels=vec2(world_view.parameters.y,world_view.rect.z);
        pose.pos+=mix(vec2(-0.0625),vec2(0.0625),upper)*world_view.rect.xy/pixels;
    }
    pose.col=a.color;pose.st=a.stq;pose.fog=a.fog;
    RasterVertex result_vertex=vertex_in_rect(pose,clip_z,world_view.rect.xy);
    uint z=world_depth(a.clip);
    result_vertex.world_depth_origin_plus_one=z+1u;
    result_vertex.line_xy=vec4(start,end);
    result_vertex.line_st0=vec4(a.stq,a.fog);result_vertex.line_st1=vec4(b.stq,b.fog);
    result_vertex.line_color0=a.color;result_vertex.line_color1=b.color;
    result_vertex.line_info=vec4(steps+1.0,float(int(world_depth(b.clip))-int(z)),world_view.parameters.y,world_view.rect.w);
    if(world_has_model() && !world_model_visible(flags,third_index,a.clip,b.clip,b.clip)) {
        result_vertex.pos=vec4(-2.0,-2.0,-1.0,1.0);
    }
    return result_vertex;
}

vec4 floor_position(uint index) {
    return uintBitsToFloat(world_auxiliary[world_view.floor_info.z+index*2u]);
}

RasterVertex floor_vertex(uint vertex_index, float clip_z) {
    RasterVertex result_vertex=empty_raster_vertex();
    uint triangle=vertex_index/3u;
    uvec3 indices=uvec3(0u,triangle+1u,triangle+2u);
    uint corner=vertex_index%3u;
    precise vec4 stq=uintBitsToFloat(world_auxiliary[world_view.floor_info.z+indices[corner]*2u+1u]);
    precise mat4 chart=model_compose(world_camera.projection,world_camera.view);
    precise vec4 first=model_product(chart,floor_position(indices.x));
    precise vec4 second=model_product(chart,floor_position(indices.y));
    precise vec4 third=model_product(chart,floor_position(indices.z));
    precise vec4 clip=(corner==2u?third:(corner==1u?second:first));
    // Invalid near-plane vertices must not produce a triangle spanning the
    // target from the offscreen sentinel. Reject the entire unqualified fan triangle.
    if(first.w<=0.0 || second.w<=0.0 || third.w<=0.0) {
        result_vertex.pos=vec4(-2.0,-2.0,-1.0,1.0);return result_vertex;
    }
    uint origin=world_depth(first);
    VIn pose=empty_input();
    pose.pos=world_xy(clip);
    precise float inverse_w=model_reciprocal(clip.w);
    pose.z=field_depth_delta(clip.z,inverse_w,world_depth(clip.z,inverse_w),origin,first,second,third);
    pose.col=vec4(128.0)*world_view.tint;pose.fog=255.0*world_view.parameters.x;
    pose.st=field_texcoord(stq,clip.w);
    pose.si=((setups[world_setup_base+25u]&1048576u)!=0u?MATERIAL_AF:0u);
    result_vertex=vertex_in_rect(pose,clip_z,world_view.rect.xy);
    result_vertex.world_depth_origin_plus_one=origin+1u;
    return result_vertex;
}

// HiP triangle lists, strips and fans use the immutable WorldMeshPack order.
// The pose carries that topology alongside its existing geometry flags.
vec3 unlit_triangle_row(mat4 chart,uint row,vec3 x,vec3 y,vec3 z) {
    precise vec3 sum=x*chart[0][row];
    sum=sum+y*chart[1][row];
    sum=sum+z*chart[2][row];
    return sum+vec3(chart[3][row]);
}
RasterVertex unlit_model_triangle(uint vertex,uint setup,bool repeat_material,bool compact) {
    uint triangle=vertex/3u,corner=vertex%3u;
    uint mesh_flags=uint(world_view.xy_kind.z);
    if (compact && (mesh_flags&256u)!=0u) {
        triangle=world_local_word(world_mesh_metadata()+triangle);
    }
    uint topology=(mesh_flags>>5u)&7u;
    uint base=topology==3u ? triangle*3u : triangle;
    uvec3 indices=uvec3(topology==5u ? 0u : base,base+1u,base+2u);
    uint source_index=indices[corner];
    precise mat4 chart=world_unlit_chart(world_model.camera);
    vec3 a=world_local_vec4(indices.x*4u).xyz;
    vec3 b=world_local_vec4(indices.y*4u).xyz;
    vec3 c=world_local_vec4(indices.z*4u).xyz;
    precise vec3 x=vec3(a.x,b.x,c.x),y=vec3(a.y,b.y,c.y),z_input=vec3(a.z,b.z,c.z);
    precise vec3 w=unlit_triangle_row(chart,3u,x,y,z_input);
    precise vec3 inverse=vec3(model_reciprocal(w.x),model_reciprocal(w.y),model_reciprocal(w.z));
    precise vec3 sx=unlit_triangle_row(chart,0u,x,y,z_input)*inverse;
    precise vec3 sy=unlit_triangle_row(chart,1u,x,y,z_input)*inverse;
    uint program=world_model.info.x;
    uint primitive_flags=topology | (topology==4u ? (triangle&1u)<<8u : 0u);
    if(!projected_model_visible(primitive_flags,program,w,vec2(sx.x,sy.x),vec2(sx.y,sy.y),vec2(sx.z,sy.z))) {
        RasterVertex rejected=empty_raster_vertex();
        rejected.pos=vec4(-2.0,-2.0,-1.0,1.0);
        return rejected;
    }
    uvec2 fixed_xy=uvec2(model_fixed(sx[corner],4u),model_fixed(sy[corner],4u))&uvec2(65535u);
    precise vec2 logical=(vec2(fixed_xy)-world_view.xy_kind.xy)/16.0;
    // The visibility test needs only XY/W. Project depth only for accepted
    // triangles, preserving the original per-corner product and rounding.
    precise vec3 depth=unlit_triangle_row(chart,2u,x,y,z_input)*inverse;
    uvec3 codes=(uvec3(model_fixed(max(depth.x,0.0),4u),model_fixed(max(depth.y,0.0),4u),
        model_fixed(max(depth.z,0.0),4u))>>4u)&16777215u;
    uint origin=codes.x,z=codes[corner];

    uint flags=setups[setup];
    uint count=world_view.source_count;
    uint color_index=(flags&1u)!=0u?source_index:indices.z;
    precise vec4 color=world_local_vec4(count*8u+color_index*4u);
    if(program==9u || program==10u) color=color*world_model.color;
    precise vec3 stq=world_local_vec4(count*12u+source_index*4u).xyz;
    if(program==7u || program==10u) stq.xy=stq.xy+world_model_uv_offset();
    stq=stq*inverse[corner];
    VIn pose=empty_input();
    pose.pos=world_aperture(logical);
    pose.col=(model_color(color)*255.0)*world_view.tint;
    pose.st=vec3(stq.xy*world_view.uv_transform.xy+world_view.uv_transform.zw*stq.z,stq.z);
    pose.z=float(int(z)-int(origin));
    pose.fog=255.0*world_view.parameters.x;
    pose.si=(setups[setup+25u]&1048576u)!=0u?MATERIAL_AF:0u;
    if((flags&(F_ATE|1u))==(F_ATE|1u) && (setups[setup+7u]&7u)>1u) {
        precise float av=world_vertex_alpha(indices.x);
        precise float bv=world_vertex_alpha(indices.y);
        precise float cv=world_vertex_alpha(indices.z);
        if(av!=bv || av!=cv) pose.si|=TRUNCATE_TEST_ALPHA;
    }
    vec4 repeat_bounds=vec4(0.0);
#ifdef AT1_INTERLOCK_DEPTH
    // Equal authored codes make the interpolated delta identically zero.
    // Sloped triangles retain the full Z16 bound, including raster-edge
    // extrapolation where a corner-only maximum would not prove coverage.
    float clip_z=interlock_depth_bound(all(equal(codes,uvec3(origin))) ? origin : 65535u);
#else
    float clip_z=1.0;
    if (raster.pc_material==2u || repeat_material) {
        // An ordinary D32 material always writes min(interpolated GS Z,
        // setup limit, Z24). Float and raw feedback can retain an unrelated
        // destination depth, so only the ordinary contract uses this bound.
        uint maximum=min(setups[setup+23u],16777215u);
        if (repeat_material) {
            // TEX0 extents are powers of two. Normalizing the +/-1e30
            // texel clamp here preserves its exact bound for each axis.
            uint extent=setups[setup+15u];
            vec2 size=vec2(1u<<(extent&255u),1u<<(extent>>8u));
            repeat_bounds.xy=(flags&2u)!=0u ? vec2(1e30)/size : vec2(0.0);
            if ((flags&2u)!=0u && setups[setup+37u]==3u) {
                uint rgba=setups[setup+38u];
                repeat_bounds.xy=vec2(-1.0-float(rgba&65535u),float(rgba>>16u));
            }
            repeat_bounds.z=float(maximum);
            repeat_bounds.w=(pose.si&TRUNCATE_TEST_ALPHA)!=0u ? 0.0 : 0.001;
        }
        if (all(equal(codes,uvec3(origin)))) maximum=min(maximum,origin);
        // Use the same conservative margin as the field triangle raster.
        clip_z=min(1.0,(float(maximum)+32.0)*(1.0/16777216.0));
    }
#endif
    RasterVertex result=vertex_in_rect(pose,clip_z,world_view.rect.xy);
    result.world_uv_bounds=repeat_bounds;
    result.world_depth_origin_plus_one=origin+1u;
    return result;
}

RasterVertex panorama_vertex(uint index,uint instance,bool conservative_depth) {
    precise vec4 corner=world_view.billboard[index];
    precise vec2 xy=corner.xy;
    if(instance!=0u) {
        bool right=world_view.parameters.z==-2.0;
        precise float edge=right ? world_view.billboard[1].x : world_view.billboard[0].x;
        xy.x=2.0*edge-xy.x;
    }
    uint count=world_view.source_count;
    precise vec4 source=world_local_vec4(count*12u+4u*index);
    precise vec2 uv=source.xy*world_view.uv_transform.xy+world_view.uv_transform.zw;
    VIn pose=empty_input();
    pose.pos=world_aperture(xy);
    pose.st=(setups[world_setup_base]&F_FST)!=0u ? vec3(uv*16.0,1.0) : vec3(uv*corner.w,source.z*corner.w);
    pose.col=unpack_source_color(world_local_word(count*16u))*world_view.tint;
    pose.fog=uintBitsToFloat(world_local_word(count*17u+index))*world_view.parameters.x;
    pose.si=(setups[world_setup_base+25u]&1048576u)!=0u ? MATERIAL_AF : 0u;
    precise float clip_z=conservative_depth ? min(1.0,(corner.z+32.0)*(1.0/16777216.0)) : 0.5;
    RasterVertex result=vertex_in_rect(pose,clip_z,world_view.rect.xy);
    result.world_depth_origin_plus_one=uint(corner.z)+1u;
    return result;
}

RasterVertex world_vertex_output(WorldIndex v, uint instance, uint vertex_index, bool conservative_depth) {
    // All exact World depth exports are at most 0xffffff / 2^24.
    // The full-range bound is also valid for clipped/sloped/discrete geometry.
    // Keep Z proportional to W across homogeneous clipping; rejected
    // primitives retain their original out-of-volume sentinel.
#ifdef AT1_INTERLOCK_DEPTH
    precise float default_z=interlock_depth_bound(65535u);
#else
    precise float default_z=(conservative_depth?1.0:0.5);
#endif
#ifdef AT1_FIELD_FLOOR_ONLY
    return floor_vertex(vertex_index,default_z);
#endif
#ifdef AT1_FIELD_PANORAMA_ONLY
    return panorama_vertex(v.source,instance,conservative_depth);
#endif
#ifndef MODEL_VERTEX
    if(!AT1_SIMPLE_FIELD_SURFACE && !PARTICLE_VERTEX && !AT1_MODEL_TRIANGLES && world_view.parameters.z<0.0) {
        return panorama_vertex(v.source,instance,conservative_depth);
    }
#endif
    if(!AT1_SIMPLE_FIELD_SURFACE && !AT1_MODEL_TRIANGLES && !UNLIT_MODEL && !QMAP_BILLBOARD && world_view.floor_info.x!=0u) {return floor_vertex(vertex_index,default_z);}
    if (AT1_RIGID_MODEL_TRIANGLES || UNLIT_MODEL || (world_has_model() && world_model.info.x!=5u))
        world_rigid_chart=model_compose(world_model.camera,world_view.model);
    if (!UNLIT_MODEL && !QMAP_BILLBOARD && !world_is_particle() && (!world_has_model() || instance!=0u))
        prepare_field_chart();
    // Each topology stream starts at local vertex zero for every mesh.
    bool discrete=!AT1_SIMPLE_FIELD_SURFACE && !AT1_MODEL_TRIANGLES && !QMAP_BILLBOARD && world_view.xy_kind.w>=2.0;
    bool rectangle=!AT1_MODEL_TRIANGLES && world_view.xy_kind.w==1.0;
    uint ordinal=vertex_index/((rectangle || discrete)?6u:3u);
    uint topology=(uint(world_view.xy_kind.z)>>5u)&7u;
    uvec3 indices=world_primitive_indices(topology,ordinal);
    uint first_index=indices.x,second_index=indices.y,third_index=indices.z;
    uint flags=topology|(topology==4u ? (ordinal&1u)<<8u : 0u);
    uint source_index=(discrete?first_index:(rectangle?second_index:v.source));
    bool flat_triangle=!rectangle && !discrete && !world_uniform_rgba() && (setups[world_setup_base]&1u)==0u;
    // Field and unlit colors use only their own attribute. Fetch the
    // provoking color with the primary vertex, without running its UV,
    // pose or fog calculations a second time. Lit HiP still evaluates
    // the provoking vertex with its own normal and position.
    bool attribute_color=UNLIT_MODEL || !world_has_model();
    uint primary_color=flat_triangle && attribute_color ? third_index : source_index;
    bool lit_provoking=flat_triangle && !attribute_color && source_index!=third_index;
    bool extra=rectangle || discrete || lit_provoking;
    uint other_index=(discrete?second_index:(rectangle?first_index:third_index));
    WorldVertexResult source,other;
    // Rectangles, lines and flat color share a second source evaluation.
    // Keep the full vertex program at one call site in the generated shader.
    for (uint which=0u; which<(extra?2u:1u); ++which) {
        uint index=which==0u?source_index:other_index;
        WorldVertexResult result=world_vertex(index,which==0u?primary_color:other_index);
        if (which==0u) source=result;
        else other=result;
    }
    if(discrete) {return world_discrete_vertex(v.source,flags,third_index,default_z,source,other);}
    precise vec4 first=source.clip;precise vec4 second=source.clip;precise vec4 third=source.clip;
    bool modeled=world_has_model();
    bool particle=world_is_particle();
    bool model_clip=modeled && world_model.info.x!=0u && world_model.info.x!=5u;
    // XY and Z use the same untruncated W. ST/Q still takes its own
    // reciprocal of truncated W in world_vertex.
    precise float inverse_w=model_reciprocal(source.clip.w);
    precise vec2 xy=world_aperture(world_logical_xy(source.clip.xy,inverse_w));
    precise vec4 uv_bounds=vec4(0.0);
    // Sprites use the second corner's integer depth for all six vertices.
    // Compute it once instead of projecting the same depth twice.
    uint vertex_z=world_depth(source.clip.z,inverse_w);
    uint z_origin=vertex_z;
    if(rectangle) {
        WorldVertexResult a=other;
        first=a.clip;
        uvec2 corner=uvec2(v.source)&uvec2(1u,2u);
        xy=mix(world_xy(first),xy,notEqual(corner,uvec2(0u)));
        if((setups[world_setup_base]&16u)!=0u) {
            precise vec2 ua=a.stq.xy/16.0;precise vec2 ub=source.stq.xy/16.0;
            precise vec2 low=floor(min(ua,ub));
            uv_bounds=vec4(low,max(low,ceil(max(ua,ub))-1.0));
        }
        source.stq=vec3(mix(a.stq.xy,source.stq.xy,notEqual(corner,uvec2(0u))),source.stq.z);
    } else {
        if(qmap_axial_depth()) {
            if(source_index!=first_index) {first=qmap_neighbor_depth(first_index);}
            if(source_index!=second_index) {second=qmap_neighbor_depth(second_index);}
            if(source_index!=third_index) {third=qmap_neighbor_depth(third_index);}
        } else if(!modeled && !particle) {
            if(source_index!=first_index) {first=world_field_neighbor_depth(first_index);}
            if(source_index!=second_index) {second=world_field_neighbor_depth(second_index);}
            if(source_index!=third_index) {third=world_field_neighbor_depth(third_index);}
        } else {
            if((!particle || model_clip) && source_index!=first_index) {first=world_primitive_origin(first_index);}
            if(model_clip) {
                if(source_index!=second_index) {second=world_unskinned_clip(second_index);}
                if(source_index!=third_index) {third=lit_provoking ? other.clip : world_unskinned_clip(third_index);}
            }
        }
        if(lit_provoking) {source.color=other.color;}
        // Particles and the first corner already have the origin code.
        if(!particle && source_index!=first_index) {z_origin=world_depth(first);}
    }
    VIn pose=empty_input();
    pose.pos=xy;
    pose.z=(!modeled && !particle && !rectangle)
        ? field_depth_delta(source.clip.z,inverse_w,vertex_z,z_origin,first,second,third)
        : float(int(vertex_z)-int(z_origin));
    pose.col=source.color;pose.fog=source.fog;pose.st=source.stq;
    pose.si=((setups[world_setup_base+25u]&1048576u)!=0u?MATERIAL_AF:0u);
    if(!rectangle && !world_uniform_rgba() && (setups[world_setup_base]&(F_ATE|1u))==(F_ATE|1u) && (setups[world_setup_base+7u]&7u)>1u) {
        precise float a=world_vertex_alpha(first_index);
        precise float b=world_vertex_alpha(second_index);
        precise float c=world_vertex_alpha(third_index);
        if(a!=b || a!=c) {pose.si|=TRUNCATE_TEST_ALPHA;}
    }
    // Front-facing primitives retain the source's exact affine raster chart.
    // GPU homogeneous clipping owns field triangles crossing the camera plane.
    bool in_front=modeled || (first.w>0.0 && second.w>0.0 && third.w>0.0);
    precise float clip_z=default_z;
    // Field triangles already projected all three corners for near-plane
    // clipping. Equal Z and W prove a zero depth delta over the entire
    // triangle. Reuse that depth to reject hidden layers before shading.
    bool flat_field=!modeled && !particle && all(equal(first.zw,second.zw)) && all(equal(first.zw,third.zw));
#ifdef AT1_INTERLOCK_DEPTH
    // Clipped rigid models already fetched these three source projections.
    // The skinned/unknown paths do not prove all corner depths here.
    bool flat_model=model_clip && all(equal(first.zw,second.zw)) && all(equal(first.zw,third.zw));
    if(conservative_depth && in_front && (rectangle || flat_field || flat_model)) {
        clip_z=interlock_depth_bound(z_origin);
    }
#else
    if(conservative_depth && in_front && (rectangle || flat_field)) {
        // Leave 32 native codes of headroom for raster interpolation.
        // The fragment still applies its exact material depth mask, so
        // using the unmasked origin here needs no extra storage read.
        clip_z=min(1.0,(float(z_origin)+32.0)*(1.0/16777216.0));
    }
#endif
    RasterVertex result_vertex=vertex_in_rect(pose,clip_z,world_view.rect.xy);
    result_vertex.pos*=(in_front?1.0:source.clip.w);
    result_vertex.world_depth_origin_plus_one=z_origin+1u;
    result_vertex.world_uv_bounds=uv_bounds;
    if(model_clip && !world_model_visible(flags,third_index,first,second,third)) {
        result_vertex.pos=vec4(-2.0,-2.0,-1.0,1.0);
    }
    if(!AT1_SIMPLE_FIELD_SURFACE && !UNLIT_MODEL && instance!=0u) {
        precise vec3 reflected=world_reflected_xy(source.clip);
        if(reflected.z==0.0) {result_vertex.pos=vec4(-2.0,-2.0,-1.0,1.0);}
        else {
            precise vec2 p=reflected.xy/world_view.rect.xy;
            result_vertex.pos=vec4(p.x*2.0-1.0,1.0-p.y*2.0,default_z,1.0);
        }
    }
    return result_vertex;
}

