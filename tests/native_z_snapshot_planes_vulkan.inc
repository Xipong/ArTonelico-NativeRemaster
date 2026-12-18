// The shared offscreen harness wraps the real per-plane Vulkan copy calls.
namespace ps2::renderer::gpu {
namespace {
void native_z_only_snapshot_order() {
    constexpr unsigned w=2560,h=1440;
    constexpr unsigned count=96;
    constexpr unsigned sources[]{0x983c2840u,0xc0d86529u};
    constexpr unsigned bg=0x712f1b0d, date_bg=0xf21f2719, base=0xa0000123u;
    struct Result {
        std::vector<unsigned> rgba;
        std::vector<unsigned> depth;
        std::array<unsigned,2> copies;
        std::array<std::uint64_t,2> bytes;
    };
    const auto run=[&](bool control) {
        seal_reset();
        hw::scene_extent(w,h,width,height);
        const std::array images{seal_texture_source(0xf40300u,sources[0]),seal_texture_source(0xf40301u,sources[1])};
        auto seed=state(0,PSMCT32);
        seed.ctx[0].zbuf=0x80u; // separate native Z32, not the hardware float approximation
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
        // Bit 2 of alpha is clear in both source colors and both backgrounds.
        // A partial mask still requires the reference destination read.
        if (control) text.ctx[0].frame|=0x04000000ull<<32;
        unsigned position=0; // isolate plane skipping from adjacent snapshot batching
        const auto emit=[&](State s,unsigned x,unsigned y,unsigned z,unsigned bank) {
            s.ctx[0].tex0=(1ull<<14)|(1ull<<34)|(1ull<<35); // CT32 1x1, DECAL RGBA
            std::array<Vertex,3> v{};
            for (unsigned i=0;i<v.size();++i) {
                v[i].x=16*(x+(i==1?5:0));v[i].y=16*(y+(i==2?4:0));
                v[i].u=v[i].v=8;v[i].z=z;v[i].q=1.0f;
            }
            queue_vertices(s,v,++position,images[bank]);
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
        need(hw::scene_picture({fixture_color,width,height,651},true).width==w,
             "ordered triangles must reach the QHD attachment");
        const auto image=seal_pixels();
        need(bool(image),"ordered triangles failed to seal");
        hw::scene_prepare();
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto before_copies=seal_copy_planes;
        const auto before_bytes=seal_copy_plane_bytes;
        count_seal_work=true;
        hw::scene_encode(encoder,~0u);
        count_seal_work=false;

        const auto commands=at1VkEncoderFinish(encoder);
        at1VkSubmit(g_device,1,&commands);
        at1VkCommandBufferRelease(commands);
        at1VkEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.rgba=seal_read(image);
        result.depth=seal_depth_read();

        // A new Z-only draw must not detach the still-published color or
        // copy its destination RGBA, even when exact Z32 needs a snapshot.
        auto depth_only=text;
        depth_only.ctx[0].frame|=0xffffffffull<<32;
        emit(depth_only,56,2,base+2,0);
        hw::scene_position(position+1);
        need(hw::scene_picture({fixture_color,width,height,653},true).width==w,
             "depth-only writer retains the selected color");
        const auto later=seal_pixels();
        need(later && later.color==image.color,"depth-only write must not detach published color");
        hw::scene_prepare();
        const auto depth_encoder=at1VkBeginEncoding(g_device);
        const auto color_copies=seal_copy_planes[0];
        count_seal_work=true;
        hw::scene_encode(depth_encoder,~0u);
        count_seal_work=false;
        need(seal_copy_planes[0]==color_copies,"depth-only write must not snapshot destination RGBA");

        const auto depth_commands=at1VkEncoderFinish(depth_encoder);
        at1VkSubmit(g_device,1,&depth_commands);
        at1VkCommandBufferRelease(depth_commands);at1VkEncoderRelease(depth_encoder);
        hw::scene_submitted();
        need(seal_read(later)==result.rgba && seal_read(image)==result.rgba,"depth-only write changed a published pixel");
        result.depth=seal_depth_read();
        need(result.depth[seal_sample(57,3,w,h)]==base+2,"masked draw must still write exact Z");
        for (unsigned i=0;i<2;++i) {
            result.copies[i]=seal_copy_planes[i]-before_copies[i];
            result.bytes[i]=seal_copy_plane_bytes[i]-before_bytes[i];
        }
        return result;
    };
    const auto joined=run(false), reference=run(true);
    need(joined.rgba==reference.rgba && joined.depth==reference.depth,"Z-only snapshots changed RGBA or native Z32");
    const auto rgb=[&](unsigned x,unsigned y) {
        return joined.rgba[(2*y+1)*h/(2*height)*w+(2*x+1)*w/(2*width)];
    };
    const auto z=[&](unsigned x,unsigned y) {return joined.depth[seal_sample(x,y,w,h)];};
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
             <<" RGB bytes skipped, exact RGBA and native Z32\n";
}

void screen_source_color_dependencies() {
    constexpr unsigned base=7000u,bg=0x80586848u;
    constexpr unsigned source=0x0053b123u;
    constexpr unsigned packed=source&0x80f8f8f8u;
    const auto test_alpha=(5u<<1)|(64u<<4)|1u;
    const auto paint=[](const State &material,Quad box,unsigned rgba,unsigned z,unsigned at) {
        auto sprite=make_sprite(box,rgba);
        for (auto &point:sprite) {point.a=rgba>>24;point.z=z;}
        queue_state(material,sprite,at);
    };
    for (unsigned format:{PSMCT24,PSMCT16,PSMCT16S}) {
        seal_reset();
        hw::scene_extent(width,height,width,height);
        const bool packed_target=format!=PSMCT24;
        auto seed=state(0,packed_target ? format : PSMCT32);
        seed.ctx[0].zbuf=0x02000080u;
        seed.ctx[0].test=0x30000u;
        paint(seed,{0,0,width,height},bg,base,0);
        seal_submit();

        auto material=state(0,format);
        material.ctx[0].zbuf=seed.ctx[0].zbuf;
        if (packed_target) {
            material.dthe=1;
            material.dimx=0x0347034703470347ull;
            material.ctx[0].frame|=0x01070707ull<<32; // bits outside RGBA5551
            material.ctx[0].zbuf|=1ull<<32;
        } else {
            material.prim|=0x40u;
            material.ctx[0].alpha=0x44u;
            material.ctx[0].test=0x50000u|(1u<<12)|test_alpha;
        }
        const auto copied=seal_copy_plane_bytes[0];
        count_seal_work=true;
        paint(material,{1,1,7,10},packed_target ? source : source|0x80000000u,base+1,1);
        seal_submit();
        count_seal_work=false;
        need(seal_copy_plane_bytes[0]==copied,"source-only color should submit without copying destination RGBA");

        if (packed_target) {
            auto masked=material;
            masked.ctx[0].frame|=0x08ull<<32; // keep the previous low packed red bit
            paint(masked,{10,1,7,10},source,base+1,2);
            auto rgb_only=material;
            rgb_only.ctx[0].test=(3u<<12)|test_alpha;
            paint(rgb_only,{20,1,7,10},source,base+1,3);
        } else {
            // With a fractional factor the same equation still reads Cd.
            paint(material,{20,1,7,10},source|0x40000000u,base+1,3);
        }
        hw::scene_position(4);
        const auto picture=hw::scene_picture({fixture_color,width,height,654},true);
        const auto image=seal_pixels();
        need(bool(image) && picture.width==width && picture.height==height,"read screen material fixture");
        seal_submit();
        const auto rgba=seal_read(image);
        const auto raw=seal_depth_read();
        const auto floating=seal_depth_read(fixture_color,true);
        const auto pixel=[](unsigned x) {return 2*width+x;};
        need(rgba[pixel(2)]==(packed_target ? packed : source|0x80000000u),
            "source-only color preserves packed encoding or CT24 alpha");
        if (packed_target) {
            for(unsigned y=1;y<11;++y)for(unsigned x=1;x<8;++x)
                need(rgba[y*width+x]==packed,"source DIMX introduced a checkerboard into native output");
            need(rgba[pixel(11)]==(packed|0x08u) && rgba[pixel(21)]==(packed|0x80000000u),
                "packed color must retain masked red and failed RGB_ONLY alpha");
        } else {
            need(rgba[pixel(21)]==0x80558c35u,"fractional source-over must observe destination RGB");
        }
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const bool written=!packed_target && y>=1 && y<11 &&
                ((x>=1 && x<8) || (x>=20 && x<27));
            const auto expected=base+unsigned(written);
            const auto at=y*width+x;
            need(raw[at]==expected && floating[at]==std::bit_cast<unsigned>(float(expected)/16777216.f),
                "source-only color changed exact or floating depth");
        }
    }
    std::puts("PASS packed Screen and unit source-over skip unused RGBA copies and preserve RGBA, R32, and D32.");
}

void native_live_exact_depth() {
    constexpr unsigned bg=0x80586848u,red=0x800000ffu,green=0x8000ff00u,blue=0x80ff0000u;
    constexpr float fractional=0.25f/16777216.f;
    const auto paint=[](const State &material,Quad box,unsigned rgba,unsigned z,unsigned at) {
        auto sprite=make_sprite(box,rgba);
        for (auto &point:sprite) {point.a=rgba>>24;point.z=z;}
        queue_state(material,sprite,at);
    };
    for (bool wider_raw:{false,true}) {
        seal_reset();
        hw::scene_extent(width,height,width,height);
        auto material=state(0,PSMCT24);
        material.prim|=0x40u;
        material.ctx[0].zbuf=0x02000080u;
        material.ctx[0].alpha=0x44u;
        material.ctx[0].test=0x50000u|(1u<<12)|(64u<<4)|(5u<<1)|1u;
        initialize_fixture_target(material);

        const unsigned initial_left=wider_raw ? 0x10000u : 0u;
        hw::SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
        seed.color.resize(width*height,bg);
        seed.depth.resize(width*height,std::bit_cast<unsigned>(fractional));
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            seed.integer.push_back(x<width/2 ? initial_left : 1u);
        hw::scene_restore_surface_values({std::move(seed)});
        seal_submit();

        auto before=seal_copy_plane_bytes[1];
        count_seal_work=true;
        paint(material,{0,0,width,height/2},red,0,1);
        seal_submit();
        count_seal_work=false;
        need((seal_copy_plane_bytes[1]>before)==wider_raw,
             "zero GEQUAL can avoid the raw Z copy only when the owner excludes higher bits");

        auto writer=material;
        writer.prim=6u;writer.ctx[0].test=0x30000u;
        paint(writer,{8,28,8,4},blue,7,2);
        auto read_only=material;
        read_only.ctx[0].zbuf|=1ull<<32;
        paint(read_only,{0,height/2,width,height/2},green,0,3);
        hw::scene_position(4);
        const auto picture=hw::scene_picture({fixture_color,width,height,655},true);
        const auto image=seal_pixels();
        need(bool(image) && picture.width==width && picture.height==height,"read live raw Z fixture");
        before=seal_copy_plane_bytes[1];
        count_seal_work=true;seal_submit();count_seal_work=false;
        need(seal_copy_plane_bytes[1]==before,"read-only Z compare should borrow the current plane");

        const auto rgba=seal_read(image);
        const auto raw=seal_depth_read();
        const auto floating=seal_depth_read(fixture_color,true);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const bool intervening=x>=8 && x<16 && y>=28 && y<32;
            const bool left=x<width/2, top=y<height/2;
            const auto color=intervening ? blue : !left ? bg : top ? red : green;
            const auto exact=intervening ? 7u : !left ? 1u : top ? 0u : initial_left;
            const auto depth=intervening ? 7.f/16777216.f : left && top ? 0.f : fractional;
            const auto at=y*width+x;
            need(rgba[at]==color && raw[at]==exact && floating[at]==std::bit_cast<unsigned>(depth),
                 "live raw Z comparison must preserve RGBA, raw Z, and D32 after ordered writes");
        }
    }
    seal_reset();
    hw::scene_extent(width,height,width,height);
    auto blend=state(0,PSMCT24);
    blend.prim|=0x40u;
    blend.ctx[0].frame|=0x00800000ull<<32; // Blue stays below 128, forcing a neutral partial mask.
    auto &c=blend.ctx[0];
    c.zbuf=0x102000080ull; // Z16, masked.
    c.alpha=0x62u|(25ull<<32); // Cd - ceil(Cs * 25/128).
    c.test=0x50000u;
    initialize_fixture_target(blend);

    constexpr unsigned raw_left=0x10000u+300u, raw_right=0x10000u+600u;
    hw::SceneSurfaceValue seed;
    seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
    seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
    seed.color.resize(width*height,bg);
    seed.depth.resize(width*height,std::bit_cast<unsigned>(fractional));
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
        seed.integer.push_back(x<36 ? raw_left : raw_right);
    hw::scene_restore_surface_values({std::move(seed)});
    seal_submit();

    paint(blend,{4,4,36,24},0x80000080u,300,1);
    paint(blend,{12,4,36,24},0x80008000u,300,1);
    hw::scene_position(2);
    need(hw::scene_picture({fixture_color,width,height,784},true).width==width,"seal the overlapping RGB snapshot draws");
    const auto image=seal_pixels();
    need(bool(image),"read the overlapping RGB snapshot draws");
    const auto before=seal_copy_plane_bytes;
    count_seal_work=true;seal_submit();count_seal_work=false;

    const auto rgba=seal_read(image);
    const auto raw=seal_depth_read();
    const auto floating=seal_depth_read(fixture_color,true);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const bool passed=x<36 && y>=4 && y<28;
        const unsigned r=passed && x>=4 ? 25u : 0u;
        const unsigned g=passed && x>=12 ? 25u : 0u;
        const auto at=y*width+x;
        need(rgba[at]==bg-r-(g<<8) && raw[at]==(x<36 ? raw_left : raw_right) &&
             floating[at]==std::bit_cast<unsigned>(fractional),
             "ordered RGB blending against live masked Z must preserve all three planes");
    }
    need(seal_copy_plane_bytes[0]>before[0] && seal_copy_plane_bytes[1]==before[1],
         "read-only exact Z must retain the ordered RGB snapshots only");
    std::puts("PASS live exact Z: zero GEQUAL and ordered RGB blends preserve all RGBA, R32, and D32 pixels.");
}

void native_additive_depth_sprites() {
    constexpr unsigned background=0x712f1b0du,texel=0x80e0f171u;
    struct Result {std::vector<unsigned> rgba, depth, floating;};
    const auto run=[&](bool generic,bool with_reader) {
        seal_reset();
        hw::scene_extent(width,height,width,height);
        auto material=state(0,PSMCT24);
        material.prim=0x156; // sprite, fixed UV, texture, blend
        material.texa=1u<<15;
        auto &c=material.ctx[0];
        c.zbuf=0x0a000080u; // Z16S, writable
        c.tex0=(1ull<<14)|(1ull<<34); // MODULATE RGBA
        c.alpha=0x48; // (Cs - 0) * As / 128 + Cd
        c.test=generic ? 0x30003u : 0x30000u; // ATST_ALWAYS forces the general shader
        initialize_fixture_target(material);
        hw::SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
        seed.color.resize(width*height,background);
        seed.depth.resize(width*height,std::bit_cast<unsigned>(17.25f/16777216.f));
        seed.integer.resize(width*height,17u);
        hw::scene_restore_surface_values({std::move(seed)});
        seal_submit();
        const auto texture=seal_texture_source(0xf40342u,texel);
        const auto sprite=[&](unsigned x,unsigned alpha) {
            auto vertices=make_sprite({double(x),4,10,8,.5,.5},0x808080u);
            for (auto &v:vertices) {v.a=alpha;v.z=300+x;}
            queue_state(material,vertices,1,texture);
        };
        sprite(4,0);sprite(16,64);sprite(28,255);
        if (with_reader) {
            // An adjacent source-over draw permits a local color-input pass.
            c.alpha=0x44;
            sprite(40,64);
        }
        hw::scene_position(2);
        need(hw::scene_picture({fixture_color,width,height,661},true).width==width,"seal additive sprites");
        const auto image=seal_pixels();
        seal_submit();
        return Result{seal_read(image),seal_depth_read(),seal_depth_read(fixture_color,true)};
    };
    for (bool reader:{false,true}) {
        const auto direct=run(false,reader),reference=run(true,reader);
        need(direct.rgba==reference.rgba && direct.depth==reference.depth && direct.floating==reference.floating,
             "additive depth sprites diverged from generic RGBA, R32, or D32");
        for (auto [x,a]:{std::pair{4u,0u},std::pair{16u,64u},std::pair{28u,255u}}) {
            unsigned rgba=background&0xff000000u;
            for (unsigned shift:{0u,8u,16u}) {
                const auto product=(((texel>>shift)&255u)*a)>>7;
                rgba|=std::min(255u,((background>>shift)&255u)+product)<<shift;
            }
            const auto i=7*width+x;
            need(direct.rgba[i]==rgba && direct.depth[i]==300+x &&
                 direct.floating[i]==std::bit_cast<unsigned>(float(300+x)/16777216.f),
                 "additive sprite must preserve destination alpha and write both depths at every opacity");
        }
    }
    std::puts("PASS additive CT24 sprites with flat depth: transparent, fractional and saturated.");
}

void native_alpha_tested_reverse_subtract() {
    constexpr unsigned bg=0x712f1b0du, raw_z=300u, rejected_z=600u;
    constexpr unsigned float_z=std::bit_cast<unsigned>(300.25f/16777216.f);
    struct Result {
        std::vector<unsigned> rgba, depth, floating;
    };
    const auto run=[&](bool serial) {
        seal_reset();
        hw::scene_extent(width,height,width,height);
        auto material=state(0,PSMCT24);
        material.prim=0x15bu; // IIP, texture, blend, fixed UV
        material.texa=1u<<15;
        // Blue never reaches 128, so preserving this bit forces a
        // destination read without changing the expected pixels.
        if (serial) material.ctx[0].frame|=0x00800000ull<<32;
        auto &c=material.ctx[0];
        c.zbuf=0x102000080ull; // Z16, masked
        c.tex0=(1ull<<14)|(1ull<<34); // MODULATE RGBA
        c.tex1=1u<<5; // linear
        c.alpha=0x62u|(25ull<<32); // Cd - ceil(Cs * 25/128)
        c.test=0x50000u|(1u<<12)|(64u<<4)|(5u<<1)|1u; // Z GEQUAL, alpha GEQUAL / FB_ONLY
        initialize_fixture_target(material);

        hw::SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
        seed.color.resize(width*height,bg);
        seed.depth.resize(width*height,float_z);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            seed.integer.push_back(x<38 ? raw_z : rejected_z);
        hw::scene_restore_surface_values({std::move(seed)});
        seal_submit();

        const auto texture=seal_texture_source(0xf40311u,0x803c2864u);
        for (const auto &[left,alpha]:{std::pair{4u,64u},std::pair{12u,63u},std::pair{39u,64u}}) {
            std::array<Vertex,3> vertices{};
            for (unsigned i=0;i<vertices.size();++i) {
                auto &v=vertices[i];
                v.x=16*(left+(i==1 ? 24u : 0u));
                v.y=16*(4u+(i==2 ? 24u : 0u));
                v.u=v.v=8;v.q=1.f;v.z=raw_z+(i==1 ? 24u : 0u);
                v.r=v.g=v.b=128;
                v.a=alpha;
            }
            queue_vertices(material,vertices,1,texture);
        }
        hw::scene_position(2);
        need(hw::scene_picture({fixture_color,width,height,656},true).width==width,"seal Screen subtract scene");
        const auto image=seal_pixels();
        need(bool(image),"read Screen subtract scene");
        seal_submit();
        return Result{seal_read(image),seal_depth_read(),seal_depth_read(fixture_color,true)};
    };
    const auto direct=run(false),serial=run(true);
    need(direct.rgba==serial.rgba && direct.depth==serial.depth && direct.floating==serial.floating,
         "alpha-tested attachment reverse subtract must match all three snapshot planes");
    const auto pixel=[&](unsigned x) {return direct.rgba[7*width+x];};
    need(pixel(5)==0x71231300u && pixel(14)==0x71170b00u && pixel(30)==0x71231300u && pixel(41)==bg,
         "alpha pass/failure, overlap, clamp, and rejected depth match the expected CT24 pixels");
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto at=y*width+x;
        need(direct.depth[at]==(x<38 ? raw_z : rejected_z) && direct.floating[at]==float_z,
             "masked Screen draws must preserve independent raw and fractional Z");
    }
    std::puts("PASS CT24 alpha-tested reverse subtract with exact RGBA, R32, and D32.");
}

void native_mixed_party_attachment_blend() {
    constexpr unsigned bg=0x712f1b0du, raw_z=300u, rejected_z=600u;
    constexpr unsigned float_z=std::bit_cast<unsigned>(300.25f/16777216.f);
    struct Result {
        std::vector<unsigned> rgba, depth, floating;
        unsigned color_copies{};
    };
    const auto run=[&](bool serial) {
        seal_reset();
        hw::scene_extent(width,height,width,height);
        auto material=state(0,PSMCT24);
        material.prim=0x15bu; // IIP, texture, blend, fixed UV.
        material.texa=1u<<15;
        // Blue never reaches 128, so preserving this bit forces a
        // destination read without changing the expected pixels.
        if (serial) material.ctx[0].frame|=0x00800000ull<<32;
        auto &c=material.ctx[0];
        c.zbuf=0x102000080ull; // Z16, masked.
        c.tex0=(1ull<<14)|(1ull<<34);
        c.tex1=1u<<5;
        c.alpha=0x48u; // Cd + floor(Cs * As/128).
        c.test=0x50000u|(1u<<12)|(64u<<4)|(5u<<1)|1u;
        initialize_fixture_target(material);

        hw::SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=1;
        seed.color.resize(width*height,bg);
        seed.depth.resize(width*height,float_z);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            seed.integer.push_back(x<38 ? raw_z : rejected_z);
        hw::scene_restore_surface_values({std::move(seed)});
        seal_submit();

        constexpr unsigned count=4;
        std::array<hw::ScenePrimitive,count> primitives{};
        std::array<hw::SceneMaterial,count> materials{};
        hw::SceneBatch batch{};
        const auto texture=seal_texture_source(0xf40317u,0x803c2864u);
        const auto append=[&](unsigned i,const State &s,std::span<const Vertex> vertices) {
            ++g_setup_generation;
            draw(s,vertices.data(),int(vertices.size()),{});
            auto &b=g_batch;
            need(b.primitives.size()==1 && b.materials.size()==1,"one primitive for the mixed scene batch");
            primitives[i]=b.primitives.front();
            primitives[i].material=i;
            materials[i]=std::move(b.materials.front());
            materials[i].image=texture;
            auto input=scene_input(b);
            input.primitives=primitives;
            if(i) {
                input.minx=std::min(input.minx,batch.minx);input.miny=std::min(input.miny,batch.miny);
                input.maxx=std::max(input.maxx,batch.maxx);input.maxy=std::max(input.maxy,batch.maxy);
            }
            batch=input;
            reset_batch();
        };
        const auto triangle=[&](unsigned i,unsigned left) {
            std::array<Vertex,3> vertices{};
            for (unsigned k=0;k<vertices.size();++k) {
                auto &v=vertices[k];
                v.x=16*(left+(k==1 ? 24u : 0u));
                v.y=16*(4u+(k==2 ? 24u : 0u));
                v.u=v.v=8;v.q=1.f;v.z=raw_z+(k==1 ? 24u : 0u);
                v.r=v.g=v.b=128;v.a=64;
            }
            append(i,material,vertices);
        };
        triangle(0,4);
        triangle(1,12);
        auto card=material;
        card.prim=(card.prim&~7u)|6u;
        card.ctx[0].alpha=0x62u|(25ull<<32); // Cd - ceil(Cs * 25/128).
        auto sprite=make_sprite({10,5,14,9,0.5,0.5,0,0},0x40808080u);
        for(auto &v:sprite) {v.a=64;v.z=raw_z;}
        append(2,card,sprite);
        triangle(3,39); // Rejected by the same live R32 plane.
        const hw::ScenePartySprite party{2,{{1,1,1,{}},0,true}};
        batch.party=std::span(&party,1);
        batch.materials=materials;
        batch.color_resource=fixture_color;batch.depth_resource=fixture_depth;
        hw::scene_position(1);
        hw::scene_batch(batch,false);
        hw::scene_position(2);
        need(hw::scene_picture({fixture_color,width,height,660},true).width==width,"seal the mixed party scene");
        const auto image=seal_pixels();
        need(bool(image),"read the mixed party scene");
        const auto before=seal_copy_planes[0];
        count_seal_work=true;seal_submit();count_seal_work=false;
        return Result{seal_read(image),seal_depth_read(),seal_depth_read(fixture_color,true),seal_copy_planes[0]-before};
    };
    const auto attachment=run(false),snapshot=run(true);
    need(attachment.rgba==snapshot.rgba && attachment.depth==snapshot.depth && attachment.floating==snapshot.floating,
         "ordinary attachment blends and party snapshots preserve the ordered RGBA/R32/D32 pixels");
    const auto pixel=[&](unsigned x,unsigned y) {return attachment.rgba[y*width+x];};
    need(pixel(5,7)==0x714d2f3fu && pixel(14,7)==0x715f3b5du && pixel(41,7)==bg,
         "overlapping additive triangles and the party subtract sprite match exact color and depth rejection");
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto at=y*width+x;
        need(attachment.depth[at]==(x<38 ? raw_z : rejected_z) && attachment.floating[at]==float_z,
             "the mixed masked-depth batch preserves both stored depth planes");
    }
    need(attachment.color_copies>0 && attachment.color_copies<snapshot.color_copies,
         "the party-owned sprite retains its snapshot without forcing one for each triangle");
    std::puts("PASS mixed battle batch: ordered attachment blend and party snapshot preserve RGBA, R32, and D32.");
}

void native_compose_without_snapshot_order() {
    constexpr unsigned w=3200,h=1800,count=96;
    constexpr unsigned texel=0x983c2840u,bg=0x712f1b0du,base=0xa0000123u;
    struct Result {
        std::vector<unsigned> rgba;
        std::vector<unsigned> depth;
        unsigned passes{};
        std::array<unsigned,2> copies{};
    };
    const auto run=[&](bool serial) {
        seal_reset();
        hw::scene_extent(w,h,width,height);
        const auto texture=seal_texture_source(0xf40400u,texel);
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
        s.ctx[0].tex0=(1ull<<14)|(1ull<<34)|(1ull<<35);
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
            queue_vertices(s,v,serial?i+1:1,texture);
        }
        hw::scene_position(count+1);
        need(hw::scene_picture({fixture_color,width,height,652},true).width==w,
             "native ALWAYS triangles must retain the 3200x1800 attachment");
        const auto image=seal_pixels();
        need(bool(image),"native ALWAYS triangles failed to seal");
        hw::scene_prepare();
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto before_passes=render_passes;
        const auto before_copies=seal_copy_planes;
        count_seal_work=true;
        hw::scene_encode(encoder,~0u);
        count_seal_work=false;

        const auto commands=at1VkEncoderFinish(encoder);
        at1VkSubmit(g_device,1,&commands);
        at1VkCommandBufferRelease(commands);at1VkEncoderRelease(encoder);
        hw::scene_submitted();
        Result result;
        result.passes=render_passes-before_passes;
        for (unsigned i=0;i<2;++i) result.copies[i]=seal_copy_planes[i]-before_copies[i];
        result.rgba=seal_read(image);
        result.depth=seal_depth_read();
        return result;
    };
    const auto batched=run(false),reference=run(true);
    need(batched.rgba==reference.rgba && batched.depth==reference.depth,
         "coalescing destination-independent composition changed RGBA or exact Z32");
    const auto pixel=batched.rgba[(2*3+1)*h/(2*height)*w+(2*3+1)*w/(2*width)];
    need(pixel==((bg&0xff000000u)|(texel&0xffffffu)) &&
         batched.depth[seal_sample(3,3,w,h)]==base+1,
         "CT24 alpha preservation or FB_ONLY exact-depth ordering was lost");
    std::cout<<"PASS 3200x1800 destination-independent native composition: "<<reference.passes
             <<" -> "<<batched.passes<<" render passes, exact RGBA and native Z32\n";
}
}
}
