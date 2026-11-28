// Appended to the existing production gpu.cpp fake-WebGPU fixture.
namespace sprite_upload_test {
using namespace fake;

std::array<std::uint32_t,40> setup(std::uint32_t bp,std::uint32_t psm=PSMCT24,
                                  std::uint32_t width=640) {
    std::array<std::uint32_t,40> s{};
    s[0]=2|16; s[12]=bp; s[13]=width/64; s[14]=psm;
    s[15]=(width==640 ? 10 : 6)|(5u<<8);
    fmt_words(s[14], s[12], s[13], s.data()+25);
    return s;
}
std::array<std::uint32_t,28> sprite(std::uint32_t width=640) {
    std::array<std::uint32_t,28> r{};
    r[1]=1|0x100; // old broad upscaled-source flag must not override positive proof
    r[6]=std::bit_cast<unsigned>(float(width)); r[7]=std::bit_cast<unsigned>(32.f);
    r[15]=r[16]=std::bit_cast<unsigned>(8.f);
    r[18]=std::bit_cast<unsigned>(float(width*16+8)); r[19]=std::bit_cast<unsigned>(520.f);
    return r;
}
bool admits(std::uint32_t bp,std::uint32_t psm=PSMCT24,std::uint32_t width=640) {
    const auto s=setup(bp,psm,width); const auto r=sprite(width);
    return scene_static_sprite_texture(s.data(),r.data());
}
Range strip_range(std::uint32_t bp) { return pages(bp,10,PSMCT24,0,0,639,31); }

void tiled(std::uint32_t bp,std::uint32_t psm=PSMCT24,bool split=false) {
    for (unsigned y=0;y<32;y+=16) for (unsigned x=0;x<640;x+=16) {
        const auto payload=bytes(16*16*(psm==PSMCT24 ? 3 : 4),1+x+640*y);
        feed(state(psm,bp,10,x,y,16,16),payload,split);
        flush_image();
    }
}
void queued_point(std::uint32_t bp) {
    auto &b=g_batch;
    check(b.prims.empty(),"point fixture overwrote an open batch");
    std::uint32_t shape[kPrimWords]{}; shape[1]=3;
    b.prims.append(shape,kPrimWords); b.setups.assign(kSetupWords,0);
    b.setups[22]=g_clut_slot;
    b.fbp=bp; b.fbw=1; b.fpsm=PSMCT32;
    b.minx=b.miny=b.maxx=b.maxy=0;
}
void copy_pixel(std::uint32_t bp) {
    State copy{};
    copy.bitbltbuf=std::uint64_t(1)<<16 | std::uint64_t(bp)<<32 | std::uint64_t(1)<<48;
    copy.trxreg=1u | std::uint64_t(1)<<32;
    local_copy(copy);
}

void run() {
    fake::init(); g_pc_scene=true;
    constexpr std::uint32_t bp=0x3000;
    const auto range=strip_range(bp);
    mark_rendered(range);
    check(!admits(bp),"rendered title storage admitted without upload proof");
    tiled(bp,PSMCT24,true);
    check(g_scene_rgb_uploads.covers(range.lo,range.hi),"80 split CT24 IMAGE tiles did not prove all RGB blocks");
    check(!g_scene_rgb_uploads.covers(range.lo,range.hi,true),"CT24 upload certified retained alpha");
    check(rendered(range),"CT24 proof cleared the high-lane rendered history");
    check(admits(bp),"real producer refused fully overwritten CT24 RGB");
    check(!admits(bp,PSMCT32),"RGB certificate authorized CT32 alpha reads");
    // A real native raster batch must invalidate the positive certificate.
    queued_point(bp); flush_all();
    check(hw::scene_pending(),"queued draw was not delivered to the native scene boundary");
    check(!admits(bp),"queued raster draw left a stale RGB certificate");
    check(rendered(range),"raster draw lost the original rendered history");

    // The legacy heuristic clears the whole page after a one-pixel CT32 upload.
    // This is intentionally NOT sufficient proof for the new sprite sampler.
    feed(state(PSMCT32,bp,10,0,0,1,1),bytes(4,71));
    check(!g_rendered[range.lo>>13],"fixture did not exercise the legacy partial-page heuristic");
    check(!admits(bp),"partial CT32 upload authorized remaining rendered RGB");
    tiled(bp,PSMCT32);
    check(admits(bp,PSMCT32),"complete CT32 upload did not certify RGBA");
    // Host writes always update every subpixel uniformly. CT24 and high-lane
    // uploads can preserve an already valid full-word certificate.
    feed(state(PSMCT24,bp,10,3,3,1,1),bytes(3,2));
    feed(state(PSMT8H,bp,10,4,4,1,1),bytes(1,3));
    check(admits(bp,PSMCT32),"uniform partial/high-lane host writes lost valid RGBA proof");
    copy_pixel(bp);
    check(!admits(bp),"real local copy did not invalidate RGB ownership");

    // Partial images interrupted by another writer cannot certify the earlier
    // prefix again when their remaining payload arrives.
    scene_rgb_reset(); mark_rendered(pages(bp,1,PSMCT24,0,0,63,31));
    const auto whole=bytes(64*32*3,11);
    image_begin(state(PSMCT24,bp,1,0,0,64,32));
    image_data(whole.data(),whole.size()/2);
    check(g_image.active && g_image.done==1024,"partial IMAGE did not remain live");
    copy_pixel(bp);
    check(!g_image.rgb_uninterrupted,"copy did not invalidate the partial IMAGE prefix");
    image_data(whole.data()+whole.size()/2,whole.size()/2);
    check(!admits(bp,PSMCT24,64),"interrupted IMAGE re-certified overwritten prefix");
    feed(state(PSMCT24,bp,1,0,0,64,32),whole);
    check(admits(bp,PSMCT24,64),"fresh complete IMAGE did not recover RGB proof");

    // A queued writer retired before the first upload chunk is subsequently
    // overwritten in full and must not poison the completed image forever.
    queued_point(bp);
    feed(state(PSMCT24,bp,1,0,0,64,32),whole);
    check(admits(bp,PSMCT24,64),"prior queued writer blocked the later complete overwrite");

    // TBP need not start at an 8KiB page. Certify the actual physical blocks,
    // and reject a new write in the final straddled physical page.
    constexpr auto unaligned=bp+1;
    scene_rgb_reset(); mark_rendered(strip_range(unaligned));
    tiled(unaligned);
    check(admits(unaligned),"unaligned TBP could not use its exact uploaded blocks");
    check(!g_scene_rgb_uploads.covers(unaligned*256u-256u,unaligned*256u),
          "unaligned upload certified the preceding physical block");
    copy_pixel(unaligned+319);
    check(!admits(unaligned),"last straddled physical page escaped copy invalidation");

    // Sub-block rectangles, abandoned IMAGE prefixes, wrapping coordinates and
    // physical-VRAM overflow never create an unsupported complete-block proof.
    for (const auto &s : {state(PSMCT24,bp,1,0,0,7,8), state(PSMCT24,bp,1,1,1,7,7),
                          state(PSMCT24,bp,1,2040,0,16,16), state(PSMCT24,0x3FFF,1,0,0,64,32)}) {
        scene_rgb_reset();
        const unsigned w=unsigned(s.trxreg),h=unsigned(s.trxreg>>32);
        feed(s,bytes(w*h*3,99));
        check(std::all_of(g_scene_rgb_uploads.blocks.begin(),g_scene_rgb_uploads.blocks.end(),
                          [](auto bits){return bits==0;}),"unproven upload geometry certified RGB blocks");
    }

    // Restore keeps original VRAM/high-byte semantics but discards ephemeral
    // upload certificates; no additional data needs to enter the save format.
    tiled(bp); check(admits(bp),"pre-restore setup failed");
    fake::finish();
    std::vector<std::uint32_t> saved(kMemorySize/4),palette(kClutEntries);
    std::memcpy(saved.data(),ps2::gs::memory(),kMemorySize);
    std::vector<bool> scene_resets;
    scene_reset_observer=[&](bool source_replaced) { scene_resets.push_back(source_replaced); };
    write_state(saved,1,palette);
    scene_reset_observer={};
    check(scene_resets==std::vector<bool>{false,true},
          "state restore did not reset presentation before replacing native scene memory");
    check(!admits(bp),"state restore retained an upload certificate");
    check(std::all_of(g_scene_rgb_uploads.blocks.begin(),g_scene_rgb_uploads.blocks.end(),
                      [](auto bits){return bits==0;}),"restore left RGB block marks");
    check(std::all_of(g_scene_rgb_uploads.rgba.begin(),g_scene_rgb_uploads.rgba.end(),
                      [](auto bits){return bits==0;}),"restore left RGBA block marks");
    std::printf("Static sprite upload provenance: PASS (%d assertions; real producers and invalidation hooks)\n",checks);
}
} // namespace sprite_upload_test

int main() {
    try { sprite_upload_test::run(); return 0; }
    catch(const std::exception &error) {
        std::fprintf(stderr,"Static sprite upload provenance: FAIL: %s\n",error.what());
        return 1;
    }
}
