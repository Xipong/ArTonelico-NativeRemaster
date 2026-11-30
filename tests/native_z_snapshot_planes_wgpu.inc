// The shared offscreen harness wraps the real per-plane WGPU copy calls.
namespace ps2::gs::gpu {
namespace {
void native_z_only_snapshot_order() {
    constexpr unsigned w=2560,h=1440,zbp=0x80u*32,depth_bytes=2u*8192;
    constexpr unsigned count=96, tex_a=0x2000u, tex_b=0x2100u;
    constexpr unsigned sources[]{0x983c2840u,0xc0d86529u};
    constexpr unsigned bg=0x712f1b0d, date_bg=0xf21f2719, base=0xa0000123u;
    struct Result {
        std::vector<unsigned> rgba;
        std::array<unsigned,depth_bytes/4> depth;
        std::array<unsigned,2> copies;
        std::array<std::uint64_t,2> bytes;
    };
    const auto run=[&](bool control) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,width,height);
        at1HalQueueWriteBuffer(g_queue,g_vram,tex_a*256,&sources[0],4);
        at1HalQueueWriteBuffer(g_queue,g_vram,tex_b*256,&sources[1],4);
        hw::source_memory_written();
        auto seed=state(0,PSMCT32);
        seed.ctx[0].zbuf=0x80u; // separate packed Z32, not the hardware float approximation
        seed.ctx[0].test=0x30000;
        const auto stamp=[&](Quad shape,unsigned rgba) {
            auto v=make_sprite(shape,rgba);
            for (auto &p:v) {p.z=base;p.a=rgba>>24;}
            queue_state(seed,v,0);
        };
        stamp({0,0,width,height},bg);
        stamp({12,2,5,5},date_bg);
        seal_submit();

        auto text=seed;
        text.prim=0x113; // textured triangle, fixed UV
        text.ctx[0].test=0x50000; // Z32 GEQUAL and depth write
        text.dthe=control; // CT32 ignores DIMX; this refuses only the optimization's proof
        unsigned position=0; // isolate plane skipping from adjacent snapshot batching
        const auto emit=[&](State s,unsigned x,unsigned y,unsigned z,unsigned bank) {
            s.ctx[0].tex0=(bank?tex_b:tex_a)|(1ull<<14)|(1ull<<34)|(1ull<<35); // CT32 1x1, DECAL RGBA
            std::array<Vertex,3> v{};
            for (unsigned i=0;i<v.size();++i) {
                v[i].x=16*(x+(i==1?5:0));v[i].y=16*(y+(i==2?4:0));
                v[i].u=v[i].v=8;v[i].z=z;v[i].q=1.0f;
            }
            ++g_setup_generation;
            draw(s,v.data(),v.size());
            auto &b=g_batch;
            hw::scene_position(++position);
            hw::scene_batch({b.prims.data(),unsigned(b.prims.size()/kPrimWords),b.setups.data(),unsigned(b.setups.size()/kSetupWords),b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
                b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
            reset_batch();
        };
        for (unsigned i=0;i<count;++i) {
            const auto cell=i==1 ? 0 : i;
            // Triangle 1 would pass against the initial Z (equal), but must
            // fail after triangle 0 has written base+1. Triangle 2 must fail
            // against unmodified base-1/0; all these Z values saturate float Z.
            const auto z=i==1 ? base : i==2 ? base-1 : base+1;
            emit(text,2+cell%12*5,11+cell/12*4,z,i%2);
        }
        auto masked=text;
        masked.ctx[0].frame|=0xff000000ull<<32;
        emit(masked,2,2,base+1,0);
        auto date=text;
        date.ctx[0].test|=0xc000u; // DATE/DATM require the old high alpha bit
        emit(date,12,2,base+1,1);
        auto blend=text;
        blend.prim|=0x40u;
        auto unit=blend;
        unit.ctx[0].alpha=0x68u|(128ull<<32); // ordered Cs + Cd
        emit(unit,18,2,base+1,0);
        emit(unit,18,2,base+2,1); // same pixels, later draw must see the first
        blend.ctx[0].alpha=0x68u|(64ull<<32); // Cd + floor(Cs/2)
        emit(blend,24,2,base+1,0);
        auto reverse=blend;
        reverse.ctx[0].alpha=0x62u|(64ull<<32); // Cd - ceil(Cs/2)
        emit(reverse,30,2,base+1,0);
        auto overbright=blend;
        overbright.ctx[0].alpha=0x68u|(255ull<<32); // contribution can exceed 255
        emit(overbright,42,2,base+1,1);
        auto partial=text;
        partial.ctx[0].frame|=0x0f000000ull<<32; // bit mask, not a whole byte
        emit(partial,36,2,base+1,0);
        auto source_only=text;
        source_only.prim|=0x40u;
        source_only.ctx[0].alpha=0x24u; // (Cs-Cd)*FIX/128+Cs, FIX=0
        source_only.ctx[0].frame|=0x0000ff00ull<<32;
        emit(source_only,48,2,base+1,1);

        hw::scene_position(position+1);
        need(hw::scene_picture({0,1,PSMCT32,0,0,width,height,0,false,false,651},true).width==w,
             "ordered triangles must reach the QHD attachment");
        const auto image=hw::scene_seal_texture();
        need(bool(image),"ordered triangles failed to seal");
        hw::scene_prepare(nullptr);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto before_copies=seal_copy_planes;
        const auto before_bytes=seal_copy_plane_bytes;
        count_seal_work=true;
        if(auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)){at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);}
        count_seal_work=false;
        hw::export_dirty_surfaces(encoder);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);
        at1HalEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.rgba=seal_read(image);
        need(read_back(g_vram,depth_bytes,result.depth.data(),zbp*256),"ordered triangle Z32 readback");

        // A new Z-only draw must not detach the still-published color or
        // copy its destination RGBA, even when exact Z32 needs a snapshot.
        auto depth_only=text;
        depth_only.ctx[0].frame|=0xffffffffull<<32;
        emit(depth_only,56,2,base+2,0);
        hw::scene_position(position+1);
        need(hw::scene_picture({0,1,PSMCT32,0,0,width,height,0,false,false,653},true).width==w,
             "depth-only writer retains the selected color");
        const auto later=hw::scene_seal_texture();
        need(later && later.color==image.color,"depth-only write must not detach published color");
        hw::scene_prepare(nullptr);
        const auto depth_encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto color_copies=seal_copy_planes[0];
        count_seal_work=true;
        if(auto pass=hw::scene_encode(depth_encoder,~0u,nullptr,nullptr)){at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);}
        count_seal_work=false;
        need(seal_copy_planes[0]==color_copies,"depth-only write must not snapshot destination RGBA");
        hw::export_dirty_surfaces(depth_encoder);
        const auto depth_commands=at1HalEncoderFinish(depth_encoder,nullptr);
        at1HalSubmit(g_queue,1,&depth_commands);
        at1HalCommandBufferRelease(depth_commands);at1HalEncoderRelease(depth_encoder);
        hw::scene_submitted();
        need(seal_read(later)==result.rgba && seal_read(image)==result.rgba,"depth-only write changed a published pixel");
        need(read_back(g_vram,depth_bytes,result.depth.data(),zbp*256) &&
             result.depth[g_offz32[3][57]/4]==base+2,"masked draw must still write exact Z");
        for (unsigned i=0;i<2;++i) {
            result.copies[i]=seal_copy_planes[i]-before_copies[i];
            result.bytes[i]=seal_copy_plane_bytes[i]-before_bytes[i];
        }
        return result;
    };
    const auto joined=run(false), reference=run(true);
    need(joined.rgba==reference.rgba && joined.depth==reference.depth,"Z-only snapshots changed RGBA or packed Z32");
    const auto rgb=[&](unsigned x,unsigned y) {
        return joined.rgba[(2*y+1)*h/(2*height)*w+(2*x+1)*w/(2*width)];
    };
    const auto z=[&](unsigned x,unsigned y) {return joined.depth[((y/32)*8192+g_offz32[y%32][x])/4];};
    need(rgb(3,12)==sources[0] && z(3,12)==base+1 && rgb(13,12)==bg && z(13,12)==base,
         "exact Z oracle missed a newly written depth or the one-ULP rejection");
    need(rgb(3,3)==(bg&0xff000000u)+(sources[0]&0xffffffu) && rgb(13,3)==sources[1] && rgb(25,3)==0x984d2f2d,
         "masked alpha, DATE and blend must preserve the actual destination RGBA");
    need(rgb(19,3)==0xc0ffa876u && z(19,3)==base+2 &&
         rgb(31,3)==0x98110700u && rgb(43,3)==0xc0ffe45eu,
         "ordered unit/add/reverse-subtract attachment blends must match exact integer GS color");
    need(rgb(37,3)==((bg&0x0f000000u)|(sources[0]&~0x0f000000u)) &&
         rgb(49,3)==((bg&0x0000ff00u)|(sources[1]&~0x0000ff00u)),
         "partial-bit merge or native whole-byte source-only blend lost destination lanes");
    std::cout<<"PASS QHD exact-Z snapshots: RGB calls "<<reference.copies[0]<<" -> "<<joined.copies[0]
             <<", Z calls "<<joined.copies[1]<<", "<<reference.bytes[0]-joined.bytes[0]
             <<" RGB bytes skipped, exact RGBA and packed Z32\n";
}

void native_compose_without_snapshot_order() {
    constexpr unsigned w=3200,h=1800,count=96,zbp=0x80u*32,depth_bytes=2u*8192;
    constexpr unsigned source=0x2000u,texel=0x983c2840u,bg=0x712f1b0du,base=0xa0000123u;
    struct Result {
        std::vector<unsigned> rgba;
        std::array<unsigned,depth_bytes/4> depth;
        unsigned passes{};
        std::array<unsigned,2> copies{};
    };
    const auto run=[&](bool serial) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,width,height);
        at1HalQueueWriteBuffer(g_queue,g_vram,source*256,&texel,4);
        hw::source_memory_written();
        auto seed=state(0,PSMCT32);
        seed.ctx[0].zbuf=0x80u;
        seed.ctx[0].test=0x30000;
        auto background=make_sprite({0,0,width,height},bg);
        for (auto &v:background) {v.z=base;v.a=bg>>24;}
        queue_state(seed,background,0);
        seal_submit();

        auto s=state(0,PSMCT24);
        s.prim=0x113;
        s.ctx[0].zbuf=0x80u; // exact Z32 forces native composition even with ALWAYS
        s.ctx[0].tex0=source|(1ull<<14)|(1ull<<34)|(1ull<<35);
        for (unsigned i=0;i<count;++i) {
            // FB_ONLY alternates passing and failing alpha thresholds. The
            // color still overwrites; failed alpha must leave exact Z intact.
            s.ctx[0].test=0x30000u|(1u<<12)|((i%2 ? 200u : 100u)<<4)|(5u<<1)|1u;
            const auto cell=i==1 ? 0u : i;
            std::array<Vertex,3> v{};
            for (unsigned j=0;j<v.size();++j) {
                v[j].x=16*(2+cell%12*5+(j==1 ? 5:0));
                v[j].y=16*(2+cell/12*5+(j==2 ? 4:0));
                v[j].u=v[j].v=8;v[j].z=base+i+1;v[j].q=1;
            }
            ++g_setup_generation;
            draw(s,v.data(),v.size());
            auto &b=g_batch;
            hw::scene_position(serial ? i+1 : 1);
            hw::scene_batch({b.prims.data(),unsigned(b.prims.size()/kPrimWords),b.setups.data(),unsigned(b.setups.size()/kSetupWords),b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,
                b.zte,b.zwrite,b.minx,b.miny,b.maxx,b.maxy,nullptr,0,1},false);
            reset_batch();
        }
        hw::scene_position(count+1);
        need(hw::scene_picture({0,1,PSMCT24,0,0,width,height,0,false,false,652},true).width==w,
             "native ALWAYS triangles must retain the 3200x1800 attachment");
        const auto image=hw::scene_seal_texture();
        need(bool(image),"native ALWAYS triangles failed to seal");
        hw::scene_prepare(nullptr);
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto before_passes=render_passes;
        const auto before_copies=seal_copy_planes;
        count_seal_work=true;
        if(auto pass=hw::scene_encode(encoder,~0u,nullptr,nullptr)){at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);}
        count_seal_work=false;
        hw::export_dirty_surfaces(encoder);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalSubmit(g_queue,1,&commands);
        at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.passes=render_passes-before_passes;
        for (unsigned i=0;i<2;++i) result.copies[i]=seal_copy_planes[i]-before_copies[i];
        result.rgba=seal_read(image);
        need(read_back(g_vram,depth_bytes,result.depth.data(),zbp*256),"native ALWAYS packed Z readback");
        return result;
    };
    const auto batched=run(false),reference=run(true);
    need(batched.rgba==reference.rgba && batched.depth==reference.depth,
         "coalescing destination-independent composition changed RGBA or exact Z32");
    const auto pixel=batched.rgba[(2*3+1)*h/(2*height)*w+(2*3+1)*w/(2*width)];
    need(pixel==((bg&0xff000000u)|(texel&0xffffffu)) &&
         batched.depth[g_offz32[3][3]/4]==base+1,
         "CT24 alpha preservation or FB_ONLY exact-depth ordering was lost");
    std::cout<<"PASS 3200x1800 destination-independent native composition: "<<reference.passes
             <<" -> "<<batched.passes<<" render passes, exact RGBA and packed Z32\n";
}
}
}
