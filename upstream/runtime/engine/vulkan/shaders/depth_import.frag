#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform utexture2D integer_depth;
void main() {
    // Only owners with an exact Z16/D32 correspondence use this boundary.
    // The recorder bounds publication to the combined ordered run's writes.
    uint z=texelFetch(integer_depth,ivec2(gl_FragCoord.xy),0).r;
    gl_FragDepth=float(z)/16777216.0;
}
