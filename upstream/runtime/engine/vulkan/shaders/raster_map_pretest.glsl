// Ordered GEQUAL draws can only raise live Z16. The exact D32 snapshot
// stays a lower bound until the end of the run. Only sample it if the
// vertex upper bound is loose enough to miss significant occlusion.
// All surviving fragments still test the up-to-date R32 under interlock.
layout(set=2,binding=2) uniform texture2D map_raster_depth;
bool map_may_pass(float upper, uint z, ivec2 at) {
    float depth=float(z)*(1.0/16777216.0);
    return upper<=depth+(64.0/16777216.0) || depth>=texelFetch(map_raster_depth,at,0).r;
}
