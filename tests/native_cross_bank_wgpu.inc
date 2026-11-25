// Included by native_bank_clear_wgpu.cpp: production draw, queue and scene seal.
void cross_bank_copy() {
    constexpr U w=640, h=448, ow=1291, oh=733, bw=w/64;
    constexpr U a=0, b=0x1180, z=0x2300, scratch=0x2cc0;
    constexpr U inherit=0x756704, left=0xaa3807, right=0x42e17c, depth_rgb=0x13b5e8;
    build_tables(); need(init(Mode::primary) && g_scale==1,"offscreen GS 1x");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    need(g_pc_scene=hw::scene_init(ctx),"offscreen native scene");
    const auto boundary=[] {native_scene_extent(ow,oh,w,h,true);};
    const auto picture=[](U bp,U frame) {return hw::scene_picture({bp,bw,1,0,0,w,h,0,false,false,frame},true,true);};
    constexpr U pitch=(4*ow+255)&~255u;
    const auto seal=[&](U bp,U frame,bool resize=false) {
        auto view=picture(bp,frame);
        need(view.width==ow && view.height==oh,view.reason);
        auto rgb=make_buffer(pitch*oh,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(g_commands.size()); hw::scene_seal(rgb,pitch);
        if (resize) native_scene_extent(ow-19,oh-7,w,h,true); else boundary();
        std::vector<U> pixels(pitch*oh/4);
        need(read_back(rgb,pitch*oh,pixels.data(),0,true),"native seal RGB readback");
        wgpuBufferRelease(rgb); return pixels;
    };
    const auto pixel=[](const auto &img,U x,U y) {return img[y*(pitch/4)+x]&0xffffffu;};
    const auto framebuffer=[](U bp) {
        auto s=target(bp,PSMCT24,bw,h);
        s.ctx[0].zbuf=z/32|(10ull<<24); // keep working Z16S associated with its bank
        return s;
    };
    const auto sprite=[](int x,int y,int width,int height,U rgb,U depth=0) {
        Sprite v{};
        for(int i=0;i<2;++i) {
            auto &p=v[i]; p.x=0x7800+16*(x+i*width); p.y=0x7800+16*(y+i*height);
            p.z=depth; p.r=rgb;p.g=rgb>>8;p.b=rgb>>16;p.a=128;p.q=1;
        }
        return v;
    };
    const auto textured=[&](U dst,U src,unsigned test_mode) {
        auto s=framebuffer(dst);s.prim|=0x150; s.texa=0x8000008080ull;
        auto &c=s.ctx[0]; c.test=test_mode;c.alpha=0x8000000044ull;
        c.tex0=src|(std::uint64_t(bw)<<14)|(1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
        return s;
    };
    const auto copy=[&](U dst,U src,unsigned test_mode,U rgb,U u0=8) {
        auto v=sprite(0,0,w,h,rgb);v[0].u=u0;v[0].v=8;v[1].u=w*16+8;v[1].v=h*16+8;
        kick(textured(dst,src,test_mode),v);flush_all();
    };
    const auto seed=[&](U dst,U rgb) {kick(framebuffer(dst),sprite(0,0,w,h,rgb));flush_all();};
    boundary(); seed(a,0x26381a);
    kick(framebuffer(a),sprite(-80,0,160,h,left));
    kick(framebuffer(a),sprite(560,0,160,h,right));
    kick(framebuffer(a),sprite(160,112,320,224,0));flush_all();
    seed(b,inherit);
    kick(framebuffer(b),sprite(80,192,40,64,depth_rgb,1));flush_all();
    const auto first=seal(a,1); // A scans; work in B must keep both color and depth
    need(pixel(first,ow/12,oh/2)==left && pixel(first,11*ow/12,oh/2)==right && !pixel(first,ow/2,oh/2),"fixture lacks side pixels or AEM hole");

    // Bootstrap: an intervening, disjoint CT16S scratch gets the packed
    // scene pixels. Native CT24 copy must not suppress its reader.
    auto prep=target(scratch,PSMCT16S,8,256);
    kick(prep,sprite(0,0,512,256,0));flush_all();
    auto paint=textured(scratch,a,0x30000);paint.ctx[0].frame=prep.ctx[0].frame;
    paint.ctx[0].scissor=prep.ctx[0].scissor;paint.ctx[0].zbuf=prep.ctx[0].zbuf;
    auto stamp=sprite(0,0,512,256,0x808080);stamp[0].u=32*16+8;stamp[0].v=8;stamp[1].u=64*16+8;stamp[1].v=64*16+8;
    kick(paint,stamp);flush_all();
    copy(b,a,0x50000,0x808080);
    auto layer=textured(b,scratch,0x50000);layer.prim=(layer.prim&~7ull)|4;
    layer.ctx[0].tex0=scratch|(8ull<<14)|(10ull<<20)|(9ull<<26)|(8ull<<30)|(1ull<<34);
    auto top=sprite(240,0,160,0,0x808080), bottom=sprite(240,192,160,0,0x808080);
    for(auto *row:{&top,&bottom}) {(*row)[0].u=8;(*row)[1].u=512*16+8;}
    for(auto &v:top) v.v=8;
    for(auto &v:bottom) v.v=256*16+8;
    const Vertex t0[]={top[0],top[1],bottom[0]}, t1[]={top[1],bottom[0],bottom[1]};
    ++g_setup_generation;draw(layer,t0,3);draw(layer,t1,3);flush_all();
    const auto second=seal(b,2);
    need(pixel(second,ow/12,oh/2)==left && pixel(second,11*ow/12,oh/2)==right,"copy lost actual wide side pixels");
    need(pixel(second,ow/2,oh/2)==inherit,"CT24 AEM must keep valid destination RGB");
    need(pixel(first,ow/4,oh/2)!=depth_rgb && pixel(second,ow/4,oh/2)==depth_rgb,"GEQUAL did not read prepared bank B depth");
    need(pixel(second,ow/2,oh/5)==(left&0xf8f8f8u),"ordered CT16S reader did not see the packed scratch draw");

    seed(a,0);copy(a,b,0x30000,0x75797f);const auto third=seal(a,3);
    for(U y=0;y<oh;++y) for(U x=0;x<ow;++x) {
        U c=pixel(second,x,y), tint=((c&255)*127>>7)|(((c>>8&255)*121>>7)<<8)|(((c>>16)*117>>7)<<16);
        need(pixel(third,x,y)==tint,"second bank flip sampled stale color or remapped the aperture");
    }
    seed(b,inherit);copy(b,a,0x30000,0x808080,9);
    need(!picture(b,4).width,"non-identity UV used the copy lane");boundary();submit();

    seed(a,left);kick(framebuffer(a),sprite(0,0,64,32,right));flush_all();seal(a,5);
    State writer{};
    writer.bitbltbuf=scratch|(8ull<<16)|(1ull<<24)|(std::uint64_t(a)<<32)|(std::uint64_t(bw)<<48)|(1ull<<56);
    writer.trxreg=16|(16ull<<32);local_copy(writer); // real ordered alias write, not a synthetic revoke
    seed(b,inherit);copy(b,a,0x30000,0x808080);
    need(!picture(b,6).width,"bank reuse after alias write published stale color");
    boundary(); submit();need(wait_gpu(),"alias write and fallback completed");
    std::cout<<"PASS ordered CT24 bank copies 1291x733: packed bootstrap, flip/flip, RGB/AEM/Z, UV and written alias refusals\n";

    enum Apron { Normal, EarlySubmit, WrongPair, Neutral, High, ForeignWrite, Missing, LateResize };
    unsigned serial=20;
    const auto exercise_apron = [&](Apron mode) {
        hw::scene_reset();
        boundary();
        seed(a,0x605040);
        kick(framebuffer(a),sprite(-100,0,220,h,left));
        kick(framebuffer(a),sprite(520,0,220,h,right));flush_all();
        auto original = seal(a,serial++);
        // As in the retail stream, the CT16S scratch has a real dense view.
        // The point/FST triangles still read canonical VRAM, not that view.
        kick(prep,sprite(0,0,512,256,0));kick(paint,stamp);flush_all();
        need(g_dense_effect.target && g_dense_effect.bp==scratch && g_dense_effect.psm==PSMCT16S &&
             g_dense_effect.width==512 && g_dense_effect.height==256,"missing native CT16S scratch producer");
        seed(b,0);
        copy(b,a,0x30000,0x808080);
        if (mode == EarlySubmit) { submit(); need(wait_gpu(),"early immutable copy"); }
        if (mode == ForeignWrite) gs_copy(ctl,copy_bank); // same images, foreign canonical writer
        layer=textured(b,scratch,0x30000);layer.prim=(layer.prim&~7ull)|4;
        layer.ctx[0].tex0=scratch|(8ull<<14)|(10ull<<20)|(9ull<<26)|(8ull<<30)|(1ull<<34)|(1ull<<61);
        load_clut(layer.ctx[0].tex0,0); // real palette split, not a color or Z writer
        const U rgb = mode==Neutral?0x808080:mode==High?0xc0c0c0:0;
        top=sprite(-90,64,820,0,rgb); bottom=sprite(-90,320,820,0,rgb);
        for (auto *row:{&top,&bottom}) {(*row)[0].u=8;(*row)[1].u=512*16+8;}
        for(auto &v:top) {v.v=8;v.a=10;}
        for(auto &v:bottom) {v.v=256*16+8;v.a=10;}
        const Vertex q0[]={top[0],top[1],bottom[0]};
        Vertex q1[]={top[1],bottom[0],bottom[1]};
        if (mode==WrongPair) ++q1[0].u;
        ++g_setup_generation;draw(layer,q0,3);
        if (mode!=Missing) draw(layer,q1,3);
        flush_all();
        auto out = seal(b,serial++,mode==LateResize);
        return std::pair{std::move(original),std::move(out)};
    };
    const auto [orig,green] = exercise_apron(Normal);
    const auto [old,red] = exercise_apron(EarlySubmit);
    unsigned changes=0;
    const auto smooth=[](double x) {x=std::clamp(x,0.,1.);return x*x*(3-2*x);};
    for (U y=0;y<oh;++y) for (U x=0;x<ow;++x) {
        const U before=pixel(red,x,y), after=pixel(green,x,y);
        const double u=(x+.5)/ow, lx=u*640, ly=(y+.5)*448/oh;
        const double distance=std::max({12.5-lx,lx-627.5,64-ly,ly-320});
        const double weight=smooth(std::max(.125-u,u-.875)*8)*smooth(distance-.0625);
        const auto shift = [&](U bits) {return U(std::floor(double((before>>bits)&255u)*(1.-weight*10/128.)+.5));};
        const U ideal=shift(0)|(shift(8)<<8)|(shift(16)<<16);
        if (after!=ideal) {
            std::cerr<<"apron mismatch at "<<x<<','<<y<<": input="<<std::hex<<before
                     <<" expected="<<ideal<<" actual="<<after<<std::dec<<'\n';
            need(false,"the fringe must darken only the ordered native copy's samples outside the authored quad");
        }
        if (after != before) ++changes;
        if ((u>=.125&&u<=.875) || distance<=.0625)
            need(after==before,"apron modified classic area or double-darkened an authored corner");
        if (y==0) need(before==pixel(old,x,y) && pixel(orig,x,y)==pixel(old,x,y),"RED does not preserve old fringe");
    }
    need(changes>1000,"RED and GREEN should differ on actual side pixels");
    const auto [same_base,resized] = exercise_apron(LateResize);
    for (U y=0;y<oh;++y) for (U x=0;x<ow;++x)
        need(pixel(same_base,x,y)==pixel(orig,x,y) && pixel(resized,x,y)==pixel(green,x,y),
             "late resize changed already ordered apron/readback geometry");
    for (auto neg : {WrongPair,Neutral,High,ForeignWrite,Missing}) {
        const auto [base,refused] = exercise_apron(neg);
        for (U x=0;x<ow;++x)
            need(pixel(base,x,0)==pixel(refused,x,0),"unproved or neutral group must not add a fringe");
    }
    std::cout<<"PASS ordered feedback apron: "<<changes<<" changed samples, byte-exact center/corners, neutral/high/early-submit/wrong-pair/foreign-writer/missing controls\n";
}
