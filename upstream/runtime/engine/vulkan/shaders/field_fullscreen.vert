#version 450
void main() {
    uint i=uint(gl_VertexIndex);
    vec2 p=vec2(uvec2(i&1u,i>>1u))*4.0-vec2(1.0);
    gl_Position=vec4(p.x,-p.y,0.5,1.0);
}
