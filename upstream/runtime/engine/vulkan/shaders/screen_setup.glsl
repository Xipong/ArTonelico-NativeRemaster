layout(std430,set=0,binding=0) readonly buffer Setups { uint setups[]; };
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };

const uint WORLD_SETUP_WORDS = 0x20000000u;
const uint VERTEX_SETUP_FLAGS = 0xe0000000u;
uint setup_base(uint si) {
    uint value = si & ~VERTEX_SETUP_FLAGS;
    return (si & WORLD_SETUP_WORDS) != 0u ? value : value * 60u;
}
