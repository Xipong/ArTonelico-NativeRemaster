// Included by scene_texture_seal_wgpu.cpp after the shared headless helpers.
namespace ps2::gs::gpu {
namespace {
void native_backdrop_no_copies() {
    constexpr unsigned w=2560,h=1440,zbp=0x80u*32, depth_bytes=2u*8192;
    constexpr unsigned old_rgba=0x51302010, backdrop_rgba=0xbeb17029, high_rgba=0x9947a37c;
    constexpr unsigned old_z=0x41234567, base_z=0xab000123;
    constexpr std::uint64_t plane=std::uint64_t(w)*h*4;
    enum Case { proof, same_with_ignored_fst, clipped, rejected };
    struct Result {
        std::vector<unsigned> held,new_color;
        std::array<unsigned,depth_bytes/4> depth;
        unsigned copies{};
        std::uint64_t bytes{};
    };
    const auto run=[&](Case mode) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,width,height,true);
        auto solid=state(0,PSMCT32);
        solid.ctx[0].zbuf=0x80u; // Z32, independent of color; full 32-bit writes
        solid.ctx[0].test=0x30000; // ZTE + ALWAYS
        const auto emit=[&](const State &s,Quad q,unsigned rgba,unsigned z,unsigned at) {
            auto v=make_sprite(q,rgba);
            for (auto &p:v) {p.a=rgba>>24;p.z=z;}
            queue_state(s,v,at);
        };
        // Setup uses the source origin so both wide apertures are represented
        // by real vertices, not inferred from the benchmark's dimensions.
        solid.ctx[0].xyoffset=16u*128;
        const auto over=[](double x,double y,double qw,double qh) {return Quad{x+128,y,qw,qh};};
        const auto clear=over(-12,0,88,height);
        emit(solid,clear,old_rgba,old_z,0);
        auto marker=solid;
        marker.ctx[0].zbuf|=1ull<<32;
        marker.ctx[0].test=0;
        emit(marker,over(4,20,3,3),0x36910944,0,0);
        const auto select=[&](unsigned at) {
            hw::scene_position(at);
            need(hw::scene_picture({0,1,PSMCT32,0,0,width,height,0,false,false,500+at},true).width==w,
                 "backdrop test did not select a QHD source");
            auto image=hw::scene_seal_texture();
            need(bool(image),"backdrop test did not seal a QHD source");
            return image;
        };
        const auto pinned=select(0);
        seal_submit();

        auto fill=solid;
        if (mode==same_with_ignored_fst) fill.prim|=0x100u; // unused without TME; refuses only the fast proof
        if (mode==clipped) fill.ctx[0].scissor|=8u;
        if (mode==rejected) {
            auto sprite=make_sprite(clear,backdrop_rgba);
            for (auto &v:sprite) {v.a=backdrop_rgba>>24;v.z=base_z;}
            ++g_setup_generation;
            draw(fill,sprite.data(),sprite.size());
            auto &b=g_batch;
            need(b.prims.size()==kPrimWords && b.setups.size()==kSetupWords,"rollback input must start with a real backdrop");
            std::array<unsigned,2*kPrimWords> primitives;
            std::copy_n(b.prims.data(),kPrimWords,primitives.data());
            std::copy_n(b.prims.data(),kPrimWords,primitives.data()+kPrimWords);
            primitives[kPrimWords+1]=4u; // fails only after the first primitive records
            hw::scene_position(1);
            bool refused=false;
            try {
                hw::scene_batch({primitives.data(),2,b.setups.data(),1,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
                    b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
            } catch (const std::runtime_error &e) {
                refused=std::string_view(e.what()).find("invalid discrete primitive")!=std::string_view::npos;
            }
            reset_batch();
            need(refused && !hw::scene_picture({0,1,PSMCT32,0,0,width,height,0,false,false,501},true).width,
                 "failed mixed batch must not publish a new scene");
            const auto before=seal_texture_copies;
            const auto bytes=seal_texture_copy_bytes;
            count_seal_work=true;
            seal_submit();
            count_seal_work=false;
            Result out{};
            out.copies=seal_texture_copies-before;
            out.bytes=seal_texture_copy_bytes-bytes;
            out.held=seal_read(pinned);
            return out;
        }
        emit(fill,clear,backdrop_rgba,base_z,1);
        auto test=solid;
        test.ctx[0].test=0x50000; // exact GEQUAL; both values saturate the same float Z
        emit(test,over(20,18,8,7),0xafff0000,base_z-1,2);
        emit(test,over(33,18,8,7),high_rgba,base_z+1,2);
        auto feedback=marker;
        feedback.prim=0x116;
        feedback.ctx[0].tex0=(1ull<<14)|(1ull<<34)|(1ull<<35); // current CT32 bank, DECAL/TCC
        emit(feedback,{50+128,25,7,7,0.5,0.5,0,0},0,0,3);
        const auto selected=select(4);
        need(pinned.color!=selected.color && pinned.generation!=selected.generation,
             "color fork elision reused the held source storage");
        hw::scene_prepare(nullptr);
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto begin_copies=seal_texture_copies;
        const auto begin_bytes=seal_texture_copy_bytes;
        count_seal_work=true;
        need(!hw::scene_encode(enc,1,nullptr,nullptr),"backdrop left a compute pass open");
        count_seal_work=false;
        Result out;
        out.copies=seal_texture_copies-begin_copies;
        out.bytes=seal_texture_copy_bytes-begin_bytes;
        need(!hw::scene_encode(enc,~0u,nullptr,nullptr),"backdrop observer left a compute pass open");
        hw::export_dirty_surfaces(enc);
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(enc);
        hw::scene_submitted();
        out.held=seal_read(pinned);
        out.new_color=seal_read(selected);
        need(read_back(g_vram,depth_bytes,out.depth.data(),zbp*256),"backdrop exact-Z readback");
        return out;
    };
    const auto optimized=run(proof), control=run(same_with_ignored_fst), partial=run(clipped), rollback=run(rejected);
    // Both controls need the full held-color fork. A solid CT32 replace
    // reads no destination color inside its scissor, so there is no second
    // snapshot even when the scissor leaves some pixels untouched.
    need(!optimized.copies && !optimized.bytes && control.copies==1 && control.bytes==plane,
         "expected to elide the full RGBA fork against the held-seal control");
    need(partial.copies==1 && partial.bytes==plane,
         "partial scissor must retain the old target color with one full fork");
    need(rollback.copies==1 && rollback.bytes==plane && rollback.held==control.held,
         "rollback must retain the original color fork and pinned image");
    need(optimized.held==control.held && optimized.new_color==control.new_color && optimized.depth==control.depth,
         "backdrop optimization changed retained RGBA, output RGBA/feedback or packed Z32");
    const auto pixel=[](const auto &data,unsigned x,unsigned y) {return data[y*w+x];};
    for (const auto [x,y]: {std::pair{0u,0u},std::pair{w-1,h-1},std::pair{w/2,h/2}}) {
        need(pixel(optimized.held,x,y)==old_rgba && pixel(optimized.new_color,x,y)==backdrop_rgba,
             "background/alpha or wide aperture changed");
    }
    // Chart maps the authored side positions into the centred 16:9 aperture.
    const auto x=[](unsigned source){return (width+6u*source)*w/(8u*width);};
    const auto y=[](unsigned source){return source*h/height;};
    need(pixel(optimized.new_color,x(24),y(21))==backdrop_rgba &&
         pixel(optimized.new_color,x(36),y(21))==high_rgba &&
         pixel(optimized.new_color,x(53),y(27))==backdrop_rgba &&
         pixel(partial.new_color,0,0)==old_rgba && pixel(partial.new_color,w-1,h-1)==old_rgba,
         "exact depth, feedback, or partial-scissor control did not observe the expected version");
    const auto exact=[&](const Result &r,unsigned sx,unsigned sy) {
        return r.depth[((sy/32)*8192+g_offz32[sy%32][sx])/4];
    };
    need(exact(optimized,24,21)==base_z && exact(optimized,36,21)==base_z+1 && exact(partial,0,0)==old_z,
         "Z32 oracle did not observe exact writes and preserved samples");
    std::cout<<"PASS QHD backdrop: copies "<<control.copies<<" -> "<<optimized.copies<<", "
             <<control.bytes-optimized.bytes<<" bytes skipped; exact held/current RGBA, feedback, and Z32\n";
}
}
}
