#ifndef AT1_WORLD_MODEL_GLSL
#define AT1_WORLD_MODEL_GLSL
#include "world_pose.glsl"
#ifndef AT1_RIGID_MODEL_TRIANGLES
#define AT1_RIGID_MODEL_TRIANGLES false
#endif
#ifndef UNLIT_MODEL
#define UNLIT_MODEL false
#endif
layout(std430,set=0,binding=1) readonly buffer Geometry { uint world_geometry[]; };
struct ModelParameters {
    uvec4 info;
    mat4 camera;
    mat4 normal;
    vec4 eye;
    vec4 fog;
    vec4 clip;
    vec4 color;
    vec4 coefficients[4];
    vec4 lights[3];
    vec4 light_color[4];
    mat4 blend[4];
};
layout(std140,set=0,binding=9) uniform ModelUniform { ModelParameters world_model; };
layout(std430,set=0,binding=10) readonly buffer UvLeft { uvec4 world_uv_left[]; };
layout(std430,set=0,binding=11) readonly buffer UvRight { uvec4 world_uv_right[]; };
struct ModelVertex { vec4 position; vec4 normal; vec4 stq; vec4 color; };
struct ModelResult { vec4 clip; vec3 stq; vec4 color; float fog; uvec2 raw_color; };

uint world_local_word(uint i) {
    return world_geometry[world_view.floor_info.w+i];
}

vec4 world_local_vec4(uint i) {
    return uintBitsToFloat(uvec4(world_local_word(i),world_local_word(i+1u),world_local_word(i+2u),world_local_word(i+3u)));
}

mat3 model_light_basis(mat4 normal, ModelParameters p) {
    precise mat3 light=mat3(p.lights[0].xyz,p.lights[1].xyz,p.lights[2].xyz);
    return mat3(model_product3(light,normal[0].xyz),
                  model_product3(light,normal[1].xyz),
                  model_product3(light,normal[2].xyz));
}

vec3 model_light_color(vec3 intensity, ModelParameters p) {
    precise vec3 sum=p.light_color[0].xyz*intensity.x;
    sum=sum+p.light_color[1].xyz*intensity.y;
    sum=sum+p.light_color[2].xyz*intensity.z;
    return sum;
}

vec4 model_gloss(ModelVertex vertex, mat4 model, ModelParameters p) {
    precise mat3 basis=model_light_basis(p.normal,p);
    precise vec3 raw=model_product3(basis,vertex.normal.xyz);
    precise vec3 diffuse=max(raw,vec3(0.0));
    precise mat3 normals=transpose(mat3(p.normal[0].xyz,p.normal[1].xyz,p.normal[2].xyz));
    precise mat3 rows=transpose(mat3(model[0].xyz,model[1].xyz,model[2].xyz));
    precise vec3 stretch=vec3((rows[0].x*normals[0].x+rows[0].y*normals[0].y)+rows[0].z*normals[0].z,
        (rows[1].x*normals[1].x+rows[1].y*normals[1].y)+rows[1].z*normals[1].z,
        (rows[2].x*normals[2].x+rows[2].y*normals[2].y)+rows[2].z*normals[2].z);
    precise vec3 local_eye=model_product3(normals,p.eye.xyz)-model_product3(normals,model[3].xyz);
    precise vec3 toward_eye=local_eye-vertex.position.xyz*stretch;
    precise vec3 square=toward_eye*toward_eye;
    precise float distance=sqrt((square.x+square.y)+square.z);
    precise vec3 view=toward_eye*model_reciprocal(distance);
    precise mat3 directions=transpose(basis);
    precise vec3 reflected0=vertex.normal.xyz*(diffuse.x+diffuse.x)-directions[0];
    precise vec3 reflected1=vertex.normal.xyz*(diffuse.y+diffuse.y)-directions[1];
    precise vec3 reflected2=vertex.normal.xyz*(diffuse.z+diffuse.z)-directions[2];
    precise vec3 r0=reflected0*view; precise vec3 r1=reflected1*view; precise vec3 r2=reflected2*view;
    precise vec3 hemisphere=min(trunc(raw+vec3(1.0)),vec3(1.0));
    precise vec3 reflected=vec3((r0.x+r0.y)+r0.z,(r1.y+r1.x)+r1.z,(r2.z+r2.y)+r2.x)*hemisphere;
    precise float power=p.coefficients[1].w;
    precise vec3 denominator=(reflected*power-vec3(power))-reflected;
    precise vec3 reciprocal=vec3(model_reciprocal(denominator.x),model_reciprocal(denominator.y),
                         model_reciprocal(denominator.z));
    precise vec3 specular=max(-(reflected*reciprocal),vec3(0.0));
    precise vec3 rgb=model_light_color(specular,p)*p.coefficients[1].xyz;
    rgb=rgb+p.light_color[3].xyz*p.coefficients[3].xyz;
    rgb=rgb+p.coefficients[2].xyz;
    rgb=rgb+model_light_color(diffuse,p)*p.coefficients[0].xyz;
    return vec4(min(rgb,vec3(255.0)),p.coefficients[0].w);
}

mat4 model_skin_matrix(vec4 weights, ModelParameters p) {
    precise mat4 blend=mat4(0.0);
    for(uint column=0u;column<4u;column++) {
        precise vec4 sum=p.blend[0][column]*weights.x;
        sum=sum+p.blend[1][column]*weights.y;
        sum=sum+p.blend[2][column]*weights.z;
        blend[column]=sum+p.blend[3][column]*weights.w;
    }
    return blend;
}

vec4 model_skin_position(vec4 position, mat4 model, mat4 blend, float remaining) {
    precise vec4 original=model_product(model,position);
    precise vec4 weighted=model_product(blend,position);
    return vec4(weighted.xyz+original.xyz*remaining,1.0);
}

mat4 world_rigid_chart;
ModelResult model_vertex(ModelVertex vertex, mat4 model, ModelParameters p) {
    uint program=p.info.x;
    ModelResult result;
    precise mat4 normal=p.normal;
    precise vec4 position=vec4(vertex.position.xyz,1.0);
    precise vec3 source_stq=vertex.stq.xyz;
    if(!AT1_RIGID_MODEL_TRIANGLES && !UNLIT_MODEL && program==5u) {
        // The source envelope carries four weights in XYZ.W, normal.W and
        // ST.ZW; its fifth weight is the remaining base-pose contribution.
        precise vec4 weights=vec4(vertex.position.w,vertex.normal.w,vertex.stq.zw);
        precise float remaining=1.0-(((weights.x+weights.y)+weights.z)+weights.w);
        precise mat4 blend=model_skin_matrix(weights,p);
        position=model_skin_position(position,model,blend,remaining);
        for(uint column=0u;column<3u;column++) {normal[column]=normal[column]*remaining+blend[column];}
        result.clip=model_product(p.camera,position);
        source_stq.z=1.0;
    } else {
        result.clip=model_product(world_rigid_chart,position);
    }
    precise vec4 color=vertex.color;
    if(!UNLIT_MODEL && (program==0u || program==1u || program==5u || program==11u)) {
        precise vec3 light=max(model_product3(model_light_basis(normal,p),vertex.normal.xyz),vec3(0.0));
        precise vec3 intensity=min(model_light_color(light,p)+p.light_color[3].xyz,vec3(1.0));
        color=vec4(intensity*color.xyz,color.w);
    } else if(!UNLIT_MODEL && (program==3u || program==4u)) {
        color=model_gloss(vertex,model,p);
    } else if(program==9u || program==10u) {
        color=color*p.color;
    }
    if(program==7u || program==10u) {source_stq=vec3(source_stq.xy+p.eye.xy,source_stq.z);}
    if(!UNLIT_MODEL && program==8u) {
        // Animated UV values can retain raw packed integer bits from an
        // earlier native model. Normalize before arithmetic, never as NaNs.
        source_stq.x=model_normalize(model_normalize(source_stq.x)+model_normalize(p.eye.x));
        source_stq.y=model_normalize(model_normalize(source_stq.y)+model_normalize(p.eye.y));
    }
    precise float reciprocal=model_reciprocal(result.clip.w);
    result.stq=source_stq*reciprocal;
    if(!UNLIT_MODEL && program==8u) {
        result.stq.x=model_normalize(model_normalize(source_stq.x)*model_normalize(reciprocal));
        result.stq.y=model_normalize(model_normalize(source_stq.y)*model_normalize(reciprocal));
    }
    result.color=model_color(color);
    result.raw_color=uvec2(model_fixed(color.x,0u),model_fixed(color.y,0u));
    result.fog=((program==0u || program==5u)?0.0:1.0);
    if(!UNLIT_MODEL && program==2u) {
        precise float fog=clamp((result.clip.z*reciprocal-p.fog.y)*p.fog.x,0.0,1.0);
        result.fog=float((uint(trunc(fog*4080.0))>>4u)&255u)/255.0;
    }
    return result;
}

uint world_source_count() {
    return world_view.metadata_words/((uint(world_view.xy_kind.z)&2u)!=0u?23u:18u);
}

vec2 world_model_uv_offset() {
    if((world_model.info.w&0x80000000u)==0u) return world_model.eye.xy;
    uvec2 a=world_uv_left[world_model.info.z].xy;
    uvec2 b=world_uv_right[world_model.info.w&0x7fffffffu].xy;
    precise vec2 left=vec2(model_number(a.x),model_number(a.y));
    precise vec2 right=vec2(model_number(b.x),model_number(b.y));
    if(world_model.eye.w>=1.0) return right;
    if(world_model.eye.w>0.0) {
        precise vec2 offset=left*(1.0-world_model.eye.w)+right*world_model.eye.w;
        return offset;
    }
    return left;
}

ModelResult world_model_vertex(uint index, uint color_index) {
    uint count=world_source_count();
    uint stride=count*4u;
    uint at=index*4u;
    ModelVertex source=ModelVertex(world_local_vec4(at),world_local_vec4(stride+at),
        world_local_vec4(stride*3u+at),world_local_vec4(stride*2u+color_index*4u));
    ModelParameters model=world_model;
    model.eye.xy=world_model_uv_offset();
    if(!AT1_RIGID_MODEL_TRIANGLES && !UNLIT_MODEL && model.info.x==5u && (uint(world_view.xy_kind.z)&2u)!=0u) {
        precise float residual=uintBitsToFloat(world_local_word(count*18u+index));
        precise vec4 prefix=world_local_vec4(count*19u+index*4u);
        for(uint column=0u;column<3u;column++) {
            precise vec4 prior=model.normal[column]*residual;
            prior=prior+model.blend[0][column]*prefix.x;
            prior=prior+model.blend[1][column]*prefix.y;
            prior=prior+model.blend[2][column]*prefix.z;
            model.normal[column]=prior+model.blend[3][column]*prefix.w;
        }
    }
    return model_vertex(source,world_view.model,model);
}

#endif
