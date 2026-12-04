namespace ps2::renderer::gpu {
namespace {
void native_snapshot_batch_order() {
    constexpr unsigned w=2560,h=1440;
    constexpr unsigned base=0xa0000123u,bg=0x71302010u;
    constexpr unsigned src[2]{0xa0201808u,0x302c1420u};
    struct Result {
        std::vector<unsigned> rgba;
        std::vector<unsigned> depth;
        std::array<unsigned,2> copies;
        std::array<std::uint64_t,2> bytes;
        unsigned passes,draws;
    };
    const auto run=[&](bool serial) {
        seal_reset();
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
            queue_vertices(s,v,at);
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
        auto sprite=s;
        sprite.prim=6u;
        sprite.ctx[0].test=0x50000u; // Z32 GEQUAL
        sprite.ctx[0].zbuf|=1ull<<32; // preserve the borrowed Z
        const auto paint=[&](State material,Quad bounds,unsigned rgba,unsigned z) {
            auto v=make_sprite(bounds,rgba);
            for (auto &point:v) {point.z=z;point.a=rgba>>24;}
            queue_state(material,v,serial ? ++ordinal : 77);
        };
        // Same pixels, shared Z read. The later rejected source must leave
        // both the first color and the original integer depth observable.
        paint(sprite,{3,1,6,2},src[0],base);
        paint(sprite,{3,1,6,2},src[1],base-1);
        // An intervening Z writer prevents the following read from reusing
        // the earlier snapshot, even though its rectangle is identical.
        auto writer=sprite;
        writer.ctx[0].zbuf&=~(1ull<<32);
        paint(writer,{16,1,6,2},src[1],base+2);
        paint(sprite,{16,1,6,2},src[0],base+1);
        hw::scene_position(serial ? ordinal+1 : 78);
        need(hw::scene_picture({fixture_color,width,height,660},true).width==w,
            "exact composition fixture didn't reach QHD");
        const auto image=hw::scene_seal_texture();
        need(bool(image),"exact composition seal");
        hw::scene_prepare();
        auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto before_copies=seal_copy_planes;
        const auto before_bytes=seal_copy_plane_bytes;
        const auto before_passes=render_passes,before_draws=native_draw_calls;
        count_seal_work=true;
        if(auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)){at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);}
        count_seal_work=false;

        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_device,1,&commands);
        at1HalCommandBufferRelease(commands);
        at1HalEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.rgba=seal_read(image);
        result.depth=seal_depth_read();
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
    const auto rgb=[&](unsigned x,unsigned y) {return joined.rgba[(2*y+1)*h/(2*height)*w+(2*x+1)*w/(2*width)];};
    const auto z=[&](unsigned x,unsigned y) {return joined.depth[seal_sample(x,y,w,h)];};
    need(rgb(4,5)==0x307c4c38u && z(4,5)==base+2,"overlap must observe the last visible RGBA/exact Z32");
    need(rgb(19,5)==0xa0402c14u && z(19,5)==base+1,"failed depth must leave color and Z intact");
    need(rgb(11,14)==0x30ffffffu && z(11,14)==base,"FB_ONLY must blend without updating depth");
    need(rgb(5,2)==src[0] && z(5,2)==base,"overlapping rectangles must read the live integer Z");
    need(rgb(18,2)==src[1] && z(18,2)==base+2,"an earlier rectangle's write must reach the next Z test");
    std::cout<<"PASS QHD exact snapshot batching: copies RGBA "<<reference.copies[0]<<" -> "<<joined.copies[0]
             <<", Z "<<reference.copies[1]<<" -> "<<joined.copies[1]<<", bytes "<<reference.bytes[0]+reference.bytes[1]
             <<" -> "<<joined.bytes[0]+joined.bytes[1]<<", passes "<<reference.passes<<" -> "<<joined.passes
             <<", draws "<<joined.draws<<", exact RGBA and native Z32\n";
}
}
}
