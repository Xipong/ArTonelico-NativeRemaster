// Paired execution of the normal painter, including native operation positions.
// Control requests the original capture stream (no captured replay is run).
void direct_clut() {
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
}
