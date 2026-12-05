layout(std140,set=0,binding=1) uniform Blit {
    uint width; uint height; uint current; uint previous;
    uint blend; uint out_width; uint out_height; uint options;
} blit;
