namespace ps2::gs::gpu {
namespace {
void native_snapshot_batch_order() {
    constexpr unsigned w=2560,h=1440,zbp=0x80u*32,depth_bytes=2u*8192;
    constexpr unsigned base=0xa0000123u,bg=0x71302010u;
    constexpr unsigned src[2]{0xa0201808u,0x302c1420u};
    struct Result {
        std::vector<unsigned> rgba;
        std::array<unsigned,depth_bytes/4> depth;
        std::array<unsigned,2> copies;
        std::array<std::uint64_t,2> bytes;
        unsigned passes,draws;
    };
    const auto run=[&](bool serial) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,width,height);
        auto s=state(0,PSMCT32);
        s.ctx[0].zbuf=0x80u;
        s.ctx[0].test=0x30000;
        auto seed=make_sprite({0,0,width,height},bg);
        for (auto &v:seed) {v.z=base;v.a=bg>>24;}
        queue_state(s,seed,0);
        seal_submit();

        s.prim=3u|0x40u;
        s.ctx[0].test=0x50000u|1u|(5u<<1)|(64u<<4)|(1u<<12); // Z32 GEQUAL, GEQUAL alpha / FB_ONLY
        s.ctx[0].alpha=0x68u|(64ull<<32); // Cd + floor(Cs/2), distinct from UNORM source over
        const auto emit=[&](unsigned x,unsigned y,bool lower,unsigned rgba,unsigned z,unsigned at) {
            std::array<Vertex,3> v{};
            const unsigned dx[2][3]{{0,9,0},{9,9,0}},dy[2][3]{{0,0,12},{0,12,12}};
            for (unsigned i=0;i<v.size();++i) {
                v[i].x=16*(x+dx[lower][i]);v[i].y=16*(y+dy[lower][i]);
                v[i].r=rgba;v[i].g=rgba>>8;v[i].b=rgba>>16;v[i].a=rgba>>24;
                v[i].z=z;v[i].q=1.0f;
            }
            ++g_setup_generation;
            draw(s,v.data(),v.size());
            auto &b=g_batch;
            need(b.prims.size()==kPrimWords && b.setups.size()==kSetupWords,"one ordinary composition triangle expected");
            hw::scene_position(at);
            hw::scene_batch({b.prims.data(),1,b.setups.data(),1,b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
                b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
            reset_batch();
        };
        unsigned ordinal=0;
        const auto record=[&](unsigned x,unsigned y,bool lower,unsigned rgba,unsigned z,unsigned at) {
            emit(x,y,lower,rgba,z,serial ? ++ordinal : at);
        };
        // Adjacent mesh triangles share exact edges and destination boxes;
        // four disjoint cells per frontier, then ordered overlapping layers.
        for (unsigned pass=0;pass<25;++pass) for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col) {
            const auto x=3+col*15,y=4+row*14,at=1+pass*3+row;
            record(x,y,false,src[0],pass==0 ? base+1 : base,at);
            record(x,y,true,src[1],base,at);
        }
        // True overlap must see the freshly updated Z, and the destination
        // color must be read again when depth passes but alpha fails.
        record(3,4,false,src[0],base+2,76);
        record(3,4,false,src[1],base+1,76); // rejected, not appendable to previous snapshot
        record(3,4,false,src[1],base+2,76); // blends, doesn't modify Z
        record(3,4,false,src[1],base+2,76); // blends using previous draw's new color
        hw::scene_position(serial ? ordinal+1 : 77);
        need(hw::scene_picture({0,1,PSMCT32,0,0,width,height,0,false,false,660},true).width==w,
            "exact composition fixture didn't reach QHD");
        const auto image=hw::scene_seal_texture();
        need(bool(image),"exact composition seal");
        hw::scene_prepare(nullptr);
        auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto before_copies=seal_copy_planes;
        const auto before_bytes=seal_copy_plane_bytes;
        const auto before_passes=render_passes,before_draws=native_draw_calls;
        count_seal_work=true;
        need(!hw::scene_encode(encoder,~0u,nullptr,nullptr),"exact composition left an open compute pass");
        count_seal_work=false;
        hw::export_dirty_surfaces(encoder);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.rgba=seal_read(image);
        need(read_back(g_vram,depth_bytes,result.depth.data(),zbp*256),"exact composition packed Z32 readback");
        for (unsigned i=0;i<2;++i) {
            result.copies[i]=seal_copy_planes[i]-before_copies[i];
            result.bytes[i]=seal_copy_plane_bytes[i]-before_bytes[i];
        }
        result.passes=render_passes-before_passes;
        result.draws=native_draw_calls-before_draws;
        return result;
    };
    const auto joined=run(false), reference=run(true);
    need(joined.rgba==reference.rgba && joined.depth==reference.depth,"snapshot batching changed RGBA or exact Z32");
    const bool reduced=reference.copies[0]>=603 && reference.copies[1]>=603 && reference.passes>=603 && joined.passes<=80 &&
        joined.copies[0]*2<reference.copies[0] && joined.copies[1]*2<reference.copies[1] &&
        joined.bytes[0]<reference.bytes[0] && joined.bytes[1]<reference.bytes[1] && joined.draws==reference.draws;
    if (!reduced) for (const auto *r:{&reference,&joined})
        std::cerr<<"snapshot counts: "<<r->copies[0]<<','<<r->copies[1]<<" copies, "<<r->bytes[0]<<','<<r->bytes[1]
                 <<" bytes, "<<r->passes<<" passes and "<<r->draws<<" draws\n";
    need(reduced,"exact snapshot batches must reduce physical passes/copies without changing draw order/count");
    const auto rgb=[&](unsigned x,unsigned y) {return joined.rgba[(2*y+1)*h/(2*height)*w+(2*x+1)*w/(2*width)];};
    const auto z=[&](unsigned x,unsigned y) {return joined.depth[((y/32)*8192+g_offz32[y%32][x])/4];};
    need(rgb(4,5)==0x307c4c38u && z(4,5)==base+2,"overlap must observe the last visible RGBA/exact Z32");
    need(rgb(19,5)==0xa0402c14u && z(19,5)==base+1,"failed depth must leave color and Z intact");
    need(rgb(11,14)==0x30ffffffu && z(11,14)==base,"FB_ONLY must blend without updating depth");
    std::cout<<"PASS QHD exact snapshot batching: copies RGBA "<<reference.copies[0]<<" -> "<<joined.copies[0]
             <<", Z "<<reference.copies[1]<<" -> "<<joined.copies[1]<<", bytes "<<reference.bytes[0]+reference.bytes[1]
             <<" -> "<<joined.bytes[0]+joined.bytes[1]<<", passes "<<reference.passes<<" -> "<<joined.passes
             <<", draws "<<joined.draws<<", exact RGBA and packed Z32\n";
}
}
}
