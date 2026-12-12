layout(std430,set=0,binding=0) readonly buffer Setups { uint setups[]; };
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };

const uint RASTER_SETUP_STRIDE = 44u;
const uint WORLD_SETUP_WORDS = 0x20000000u;
const uint VERTEX_SETUP_FLAGS = 0xe0000000u;
uint setup_base(uint si) {
#ifdef AT1_MAP_FEEDBACK
    // Ordered feedback and the portable gather bind one direct World material.
    // The vertex carries the sampling and alpha flags in si, with index zero.
    return 0u;
#else
    uint value = si & ~VERTEX_SETUP_FLAGS;
    return (si & WORLD_SETUP_WORDS) != 0u ? value : value * RASTER_SETUP_STRIDE;
#endif
}
