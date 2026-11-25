// Paired execution of the normal painter, including native operation positions.
// Control requests the original capture stream (no captured replay is run).
void ct24_backdrop_clut() {
    constexpr U scratch = 0x3000, sprite = 0x3200, strips = 14;
    constexpr std::uint64_t backdrop_tex0 = 0x2000000568128000ull | scratch;
    std::vector<U> input(kMemorySize/4, 0x80604020u), seed(512);
    input[0]=0x90773512u;
    for (U i=0; i<512; ++i) seed[i]=0x90300000u+i;
    // Keep physical loads on both legs; the independent generation-based
    // current-slot reuse would make most requests disappear before this test.
    const bool decode = std::exchange(g_dec_on,false);
    for (U bank : {0u, 140u}) for (bool reader : {false, true}) {
        std::vector<U> reference, palette;
        for (bool original : {true, false}) {
            write_state(input,1,seed);
            State s{}; s.prmodecont=s.colclamp=1; s.texa=128;
            auto &c=s.ctx[0]; c.frame=bank|(10ull<<16)|(1ull<<24);
            c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=1ull<<32; c.alpha=0x44;
            s.prim=0x156;
            c.tex0=backdrop_tex0;
            const auto before_upload=g_dispatches[kUpload], before_raster=g_dispatches[kRaster], before_clut=g_dispatches[kLoadClut];
            for (U row=0; row<strips; ++row) for (U layer=0; layer<2; ++layer) {
                std::vector<std::uint8_t> rgb(640*32*3);
                for (U y=0; y<32; ++y) for (U x=0; x<640; ++x) {
                    const U o=(y*640+x)*3;
                    rgb[o]=std::uint8_t(32+x%127+layer*53);
                    rgb[o+1]=std::uint8_t(64+y+layer*37);
                    rgb[o+2]=std::uint8_t(96+row*3+layer*19);
                }
                s.bitbltbuf=(1ull<<56)|(10ull<<48)|(std::uint64_t(scratch)<<32);
                s.trxreg=640ull|(32ull<<32);
                image_begin(s); image_data(rgb.data(),rgb.size());
                load_clut(c.tex0,0);
                if (reader && !row && layer==1) {
                    // An indexed kick sees the old first strip's RGB via
                    // CBP=0 before the new strip overwrites that same color.
                    // Write to an independent CT32 location outside both banks.
                    State t=s; auto &tc=t.ctx[0]; t.prim=0x116;
                    tc.frame=0x190|(1ull<<16);
                    tc.scissor=(63ull<<16)|(31ull<<48);
                    tc.tex0=sprite|(1ull<<14)|(std::uint64_t(PSMT4HL)<<20)|(1ull<<34)|(1ull<<35);
                    Vertex w[2]{}; w[1].x=w[1].y=16;
                    for (auto &v:w) v.r=v.g=v.b=v.a=128;
                    ++g_setup_generation; draw(t,w,2);
                }
                Vertex v[2]{};
                v[0].u=v[0].v=8;
                v[0].y=row*32*16;
                v[1].x=640*16; v[1].y=v[0].y+32*16;
                v[1].u=640*16+8; v[1].v=32*16+8;
                for (auto &p:v) { p.r=p.g=p.b=128; p.a=layer?64:128; }
                ++g_setup_generation; draw(s,v,2);
                flush_all();
            }
            g_bench.configured=original;
            submit(); post::drain();
            g_bench.configured=false;
            require(g_dispatches[kUpload]-before_upload==28 && g_dispatches[kRaster]-before_raster==28+unsigned(reader),
                    "backdrop upload/raster work was not preserved");
            const auto calls=g_dispatches[kLoadClut]-before_clut;
            std::printf("CT24 bank=%u indexed=%u original=%u CLUT=%llu\n",bank,unsigned(reader),unsigned(original),
                        static_cast<unsigned long long>(calls));
            require(calls==(original?28u:1u+unsigned(reader)),"backdrop CLUT physical dispatch count");
            std::vector<U> mem,pal; U scale{}; read_state(mem,scale,pal);
            require(scale==1 && pal.size()==512,"backdrop raw readback");
            if (original) { reference=mem; palette=pal; }
            require(mem==reference && pal==palette,"backdrop raw VRAM or retained CLUT changed");
            require((mem[address32(bank*32u,10,0,0)/4]&0xffffffu)==0x69523au,"old/current pair did not reach framebuffer");
            const U latched=bank ? input[0] : mem[0];
            require(pal[0]==latched && pal[16]==seed[16],"last ordered CLUT read or untouched entries changed");
            if (reader) {
                // The seeded sprite word is 0x80604020, so PSMT4HL samples 0.
                const U mid=bank ? input[0] : 0x80604020u;
                require((mem[address32(0x190*32u,1,0,0)/4]&0xffffffu)==(mid&0xffffffu),"indexed reader lost intermediate slot");
            }
        }
        std::cout<<"PASS CT24 ordered backdrop bank="<<bank<<" readers="<<reader
                 <<" upload=28 raster="<<28+reader<<" CLUT 28->"<<1+reader<<'\n';
    }
    g_dec_on=decode;
}

// A PC-authored insertion can leave palette loads pending, but it must
// materialize an IMAGE write before reserving its command position.
void authored_preop_frontier() {
    constexpr U cbp = 0x3000, texture = 0x3100;
    constexpr auto tex0 = texture | (1ull<<14) | (std::uint64_t(PSMT4HL)<<20) |
                          (std::uint64_t(cbp)<<37) | (1ull<<61);
    std::vector<U> seed(kMemorySize/4, 0x80604020u);
    write_state(seed,1,std::vector<U>(512,0x80331111u));
    const auto before = g_commands.size();
    load_clut(tex0,0);
    require(g_pre.size()==1 && authored_scene_frontier() && g_pre.size()==1 &&
            g_commands.size()==before, "palette-only authored frontier split the queue");

    State st{};
    st.bitbltbuf=(1ull<<48)|(std::uint64_t(cbp)<<32);
    st.trxreg=1ull|(1ull<<32);
    const std::uint8_t rgba[]{0x12,0x34,0x56,0x78};
    image_begin(st);
    image_data(rgba,sizeof rgba);
    require(!g_image.active && g_pre.size()==2, "mixed frontier fixture must retain IMAGE plus CLUT");
    const auto other_frame=0x1ffull|(10ull<<16)|(1ull<<24);
    require(!draw_authored_scene_for_target({},other_frame,0) && g_pre.size()==2 && g_commands.size()==before,
            "refused foreign authored target split unrelated pending work");
    require(authored_scene_frontier() && g_pre.empty() && g_commands.size()==before+2,
            "authored frontier did not materialize CLUT then IMAGE");
    submit();
    std::vector<U> mem, pal;
    U scale{};
    read_state(mem,scale,pal);
    require(scale==1 && mem[address32(cbp,1,0,0)/4]==0x78563412u && pal[0]==0x80604020u,
            "authored frontier reordered IMAGE ahead of preceding CLUT");

    const auto second = g_commands.size();
    load_clut(tex0,0);
    require(g_pre.size()==1 && authored_scene_frontier() && g_pre.size()==1 &&
            g_commands.size()==second, "draining IMAGE left a stale upload flag");
    flush_all();
    submit();
    read_state(mem,scale,pal);
    require(pal[0]==0x78563412u,"CLUT after authored frontier did not see IMAGE");
    std::cout << "PASS authored frontier: palette-only preserved, mixed queue drained in order\n";
}

// Real IMAGE payloads: thousands of small chunks in one transfer share
// bounding cells, but write disjoint pixels. Distinct overlapping transfers
// must still cut the run; a disjoint transfer can join it in the same dispatch.
void image_upload_run() {
    constexpr U bp=0x3000, pitch=4, cols=256, rows=128, chunk=8;
    std::vector<U> expected(kMemorySize/4,0x87654321u), seed(512,0x80331111u);
    write_state(expected,1,seed);
    State st{};
    st.bitbltbuf=(std::uint64_t(pitch)<<48)|(std::uint64_t(bp)<<32);
    st.trxreg=cols|(std::uint64_t(rows)<<32);
    image_begin(st);
    for (U i=0; i<cols*rows; i+=chunk) {
        std::array<std::uint8_t,chunk*4> bytes{};
        for (U j=0; j<chunk; ++j) {
            const U p=i+j, value=0x89000000u|(p*641u&0xffffffu);
            for (U k=0; k<4; ++k) bytes[j*4+k]=std::uint8_t(value>>(k*8));
            expected[address32(bp,pitch,p%cols,p/cols)/4]=value;
        }
        image_data(bytes.data(),bytes.size());
    }
    const auto single = [&](U x,U y,U value) {
        st.trxpos=(std::uint64_t(y)<<48)|(std::uint64_t(x)<<32);
        st.trxreg=1ull|(1ull<<32);
        const std::uint8_t bytes[]{std::uint8_t(value),std::uint8_t(value>>8),
                                   std::uint8_t(value>>16),std::uint8_t(value>>24)};
        image_begin(st);
        image_data(bytes,sizeof bytes);
        expected[address32(bp,pitch,x,y)/4]=value;
    };
    single(0,144,0x81234567u); // distinct transfer, separate coverage
    single(121,64,0x83456789u); // distinct transfer, overwrite first run
    require(!g_image.active && g_pre.size()==cols*rows/chunk+2,"IMAGE run was not queued");
    const auto before=g_dispatches[kUpload];
    const auto begin=std::chrono::steady_clock::now();
    flush_all();
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    submit();
    std::vector<U> mem,pal;
    U scale{};
    read_state(mem,scale,pal);
    require(scale==1 && mem==expected && pal==seed,"IMAGE run changed VRAM ordering or CLUT");
    require(g_dispatches[kUpload]-before==2,"separate IMAGE should join, overlapping IMAGE must split");
    std::cout << "PASS ordered IMAGE run: " << cols*rows/chunk << " chunks, two dispatches, planner ms=" << ms << '\n';
}

void direct_clut() {
    image_upload_run();
    authored_preop_frontier();
    ct24_backdrop_clut();
    constexpr U count=192, cbp0=0x3000, cbp1=0x3100, tbp=0x3400, fbp=0x1180;
    std::vector<U> input(kMemorySize/4,0x80202020u), seed(512);
    for (U i=0; i<512; ++i) seed[i]=0x90550000u+i;
    for (U i=0; i<16; ++i) for (U bank=0; bank<2; ++bank)
        input[address32(bank?cbp1:cbp0,1,i&7,i>>3)/4]=0x80100000u+(bank<<16)+i;
    input[address32(tbp,1,0,0)/4]=0x80008000u; // direct CT16 and 4HL index 0
    std::vector<U> reference, palette;
    for (unsigned round=0; round<6; ++round) {
        const bool control=(round%4==0 || round%4==3); // ABBA, then AB
        write_state(input,1,seed);
        State s{}; s.prmodecont=s.colclamp=1; s.texa=128;
        auto &c=s.ctx[0]; c.frame=(fbp/32u)|(10ull<<16)|(1ull<<24);
        c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=1ull<<32;
        const auto draw_sprite=[&](U psm, U x, U y) {
            s.prim=0x116;
            c.tex0=tbp|(1ull<<14)|(std::uint64_t(psm)<<20)|(1ull<<34)|(1ull<<35);
            Vertex v[2]{}; v[0].x=x*16; v[0].y=y*16;
            v[1].x=(x+1)*16; v[1].y=(y+1)*16;
            for(auto &p:v) p.r=p.g=p.b=p.a=128;
            ++g_setup_generation; draw(s,v,2);
        };
        const auto before=g_dispatches[kLoadClut], rasters=g_dispatches[kRaster];
        auto start=std::chrono::steady_clock::now();
        for(U i=0;i<count;++i) {
            // Every request names different source bytes. A changed CSA at
            // 120 must preserve the preceding partial load's inherited lanes.
            unsigned csa=i>=120?1u:0u;
            load_clut(std::uint64_t(i%2?cbp1:cbp0)<<37 | std::uint64_t(csa)<<56,0);
            draw_sprite(PSMCT16,i,4);
            if(i==80) draw_sprite(PSMT4HL,80,5); // both kinds use the SAME slot
            flush_all(); // observed command shape: palette, direct-color raster
        }
        g_bench.configured=control;
        submit(); post::drain();
        g_bench.configured=false;
        wgpuDevicePoll(g_device,true,nullptr);
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        const auto calls=g_dispatches[kLoadClut]-before;
        // Keep slot 80 (indexed consumer), 119 (different destination span),
        // and 191 (current latch for scanout/save/next submit).
        require(calls==(control?count:3u),"wrong actual CLUT dispatch count");
        std::vector<U> mem,pal; U scale{}; read_state(mem,scale,pal);
        require(scale==1 && pal.size()==512,"raw CLUT readback");
        for (U k=0;k<512;++k)
            require(pal[k]==(k<32?0x80110000u+(k&15):seed[k]),"inherited/last raw palette differs");
        require((mem[address32(fbp,10,80,5)/4]&0xffffffu)==0x100000u,"intermediate indexed consumer did not see slot 80");
        require(mem[address32(fbp,10,80,4)/4]!=input[address32(fbp,10,80,4)/4],"direct draw did not write");
        if(!round) { reference=mem; palette=pal; }
        require(mem==reference && pal==palette,"full canonical VRAM / current CLUT differ");
        std::cout<<"direct-clut round="<<round<<" control="<<control<<" loads="<<count<<" dispatched="<<calls
                 <<" raster="<<g_dispatches[kRaster]-rasters<<" paint_and_wait_ms="<<ms<<'\n';
    }
    std::cout<<"PASS direct CLUT, mixed sampler and partial overwrite, full VRAM and palette\n";

    auto initial = input;
    for (U i=0; i<16; ++i) initial[address32(0,1,i&7,i>>3)/4]=0x80412305u+i;
    State s{}; s.prmodecont=s.colclamp=1; s.texa=128ull<<32|128;
    s.prim=0x116;
    auto &c=s.ctx[0];
    c.frame=(10ull<<16)|(std::uint64_t(PSMCT24)<<24); // FBP=0 keeps region() covering CBP=0
    c.test=(1ull<<16)|(2ull<<17); // ZTE, GEQUAL
    c.scissor=(639ull<<16)|(447ull<<48);
    c.tex0=tbp|(1ull<<14)|(std::uint64_t(PSMCT16)<<20)|(1ull<<34)|(1ull<<35);
    const auto strip = [&](U x, U y, U z) {
        Vertex v[2]{}; v[0].x=x*16; v[0].y=y*16; v[1].x=(x+1)*16; v[1].y=(y+1)*16;
        for(auto &p:v) { p.r=p.g=p.b=p.a=128; p.z=z; }
        ++g_setup_generation; draw(s,v,2);
    };

    c.zbuf=(1ull<<32)|1u; // ZMSK=1, Z32 one page past FRAME at the same coordinates
    for (const bool alias : {false, true}) {
        write_state(initial,1,seed);
        const auto before_raster=g_dispatches[kRaster], before_clut=g_dispatches[kLoadClut];
        const U y=alias?0u:96u;
        constexpr U strips=64;
        for (U x=0; x<strips;++x) {
            strip(x,y,0xffffffffu);
            load_clut(std::uint64_t(x&1u)<<56,0);
        }
        flush_all(); submit(); post::drain();
        const bool scalar=alias || clut_batch_reference();
        require(g_dispatches[kRaster]-before_raster==(scalar?strips:1u),"palette reads split disjoint strips or crossed a color writer");
        if (!scalar) require(g_dispatches[kLoadClut]-before_clut==1,"disjoint partial palette loads were not grouped");
        std::vector<U> mem,pal; U scale{}; read_state(mem,scale,pal);
        const auto pixel=mem[address32(0,10,0,y)/4];
        require(pixel!=initial[address32(0,10,0,y)/4],"test color write not visible");
        require(pal[0]==(alias?pixel:initial[0]) && pal[16]==pal[0] && pal[32]==seed[32],
                "palette lost the real color dependency or inherited slots");
    }
    std::cout<<"PASS disjoint depth-tested strips group across CLUT; palette source alias stays ordered\n";

    // With FBP=ZBP=0 the Z32 swizzle moves (32,112) to the CT24 word
    // at (0,96), in a different raster tile and far from CLUT page zero.
    c.zbuf=1ull<<32;
    const U writer=address32(0,10,0,96), reader=address32(0,10,32,112);
    require(writer==0x3c000u && writer==(reader^(24u*256u)),"FRAME/Z32 alias fixture addresses");
    constexpr U written=0x80000000u, reader_z=0x80101010u;
    auto expected_palette=seed;
    for (U i=0; i<16; ++i) expected_palette[i]=initial[address32(0,1,i&7,i>>3)/4];
    for (const bool writer_first : {true, false}) {
        write_state(initial,1,seed);
        const auto before_raster=g_dispatches[kRaster], before_clut=g_dispatches[kLoadClut];
        if (writer_first) strip(0,96,0xffffffffu); else strip(32,112,reader_z);
        load_clut(0,0);
        if (writer_first) strip(32,112,reader_z); else strip(0,96,0xffffffffu);
        flush_all(); submit(); post::drain();
        require(g_dispatches[kRaster]-before_raster==2,"disjoint CLUT merged aliased FRAME/Z32 raster work");
        require(g_dispatches[kLoadClut]-before_clut==1,"FRAME/Z32 witness did not execute its CLUT load");

        // CT24 clears RGB but preserves the high byte; only the reader that
        // runs after that write can pass Z32 GEQUAL. ZMSK forbids depth writes.
        auto expected=initial;
        expected[writer/4]=written;
        if (writer_first) expected[reader/4]=written;
        std::vector<U> mem,pal; U scale{}; read_state(mem,scale,pal);
        require(scale==1 && mem==expected,"FRAME/Z32 alias changed ordered VRAM result");
        require(pal==expected_palette,"FRAME/Z32 alias changed disjoint CLUT or inherited entries");
    }
    std::cout<<"PASS FRAME/Z32 alias across disjoint CLUT: two rasters, ordered VRAM and intact palette\n";
}
