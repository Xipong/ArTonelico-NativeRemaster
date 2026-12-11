#version 450
layout(rgba8,set=0,binding=0) uniform image2D target;
void main() {
    // One full-screen triangle visits each pixel once. Interlock ordering is
    // tested by the material fixtures; this checks the storage pass boundary.
    ivec2 at=ivec2(gl_FragCoord.xy);
    ivec4 prior=ivec4(roundEven(imageLoad(target,at)*255.0));
    imageStore(target,at,vec4(prior+ivec4(at.x+1,at.y+1,3,0))/255.0);
}
