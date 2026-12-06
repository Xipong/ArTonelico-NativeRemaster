layout(std140,set=0,binding=1) uniform Blit {
    uint width; uint height; uint out_width; uint out_height;
    uint options; uint resolve_mode;
} blit;

// Matches ps2/presentation_blit.hpp: the host selects the sampling footprint.
const uint LOOK_EDGE_AA=1u, LOOK_SOFT=2u, LOOK_CUBIC=4u;
const uint RESOLVE_EXACT_AREA=1u, RESOLVE_BOUNDED_REDUCTION=2u, RESOLVE_FLOAT_AREA=3u;
const uint RESOLVE_EXACT_DOUBLE=4u, RESOLVE_EXACT_FIVE_FOUR=5u, RESOLVE_EXACT_THREE_TWO=6u;
