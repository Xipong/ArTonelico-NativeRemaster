// Included by scene_texture_seal_wgpu.cpp; production submit and CLUT/IMAGE shaders.
namespace ps2::gs::gpu {
namespace {
void native_packed_export_order(bool benchmark) {
    constexpr unsigned w=2560,h=1440,lw=640,lh=448,disp=0,zpage=288;
    constexpr unsigned runs=32, palette=0x3a00, overlap_base=31; // palette is beyond both 140-page planes
    constexpr unsigned color0=0x810d3d7bu, color1=0x92152a96u, z=0x2bc04u, source=0x7d43ab10u;
    const bool eager=os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    const auto init_picture=[](unsigned color) {
        hw::scene_reset(true);
        hw::scene_extent(w,h,lw,lh,false);
        auto s=state(disp,PSMCT32);
        s.ctx[0].frame=(s.ctx[0].frame&~(0x3full<<16))|(10ull<<16);
        s.ctx[0].scissor=(std::uint64_t(lw-1)<<16)|(std::uint64_t(lh-1)<<48);
        s.ctx[0].zbuf=zpage;
        s.ctx[0].test=0x30000; // ZTE with ALWAYS, establishes both native planes
        auto v=make_sprite({0,0,lw,lh},color);
        for(auto &p:v) { p.a=color>>24; p.z=z; }
        queue_state(s,v,0);
        s.ctx[0].zbuf|=1ull<<32; s.ctx[0].test=0;
        return s;
    };
    const auto clut=[](unsigned cbp,bool csm2=false) {
        const auto tex0=(std::uint64_t(cbp)<<37)|(std::uint64_t(csm2)<<55); // PSMCT32, 16 entries
        load_clut(tex0,csm2 ? (1u|(4u<<6)) : 0u); // CSM2 starts at x=64 in the second logical page
        g_clut_use[g_clut_slot]=clut_keep; // the independent readback observes all the selected slots
        emit_all();
        return g_clut_slot;
    };
    const auto upload=[](unsigned bp) {
        State s{};
        s.bitbltbuf=(std::uint64_t(bp)<<32)|(1ull<<48)|(std::uint64_t(PSMCT24)<<56);
        s.trxreg=1|(1ull<<32);
        const unsigned char data[]{0x24,0x5e,0x68};
        image_begin(s); image_data(data,sizeof data); emit_all();
    };
    const auto emit_mark=[](State s,unsigned color,unsigned x,unsigned y) {
        auto v=make_sprite({double(x),double(y),2,2},color);
        for(auto &p:v) p.a=color>>24;
        queue_state(s,v,static_cast<unsigned>(g_commands.size()));
    };
    const auto batch=[&](unsigned count,bool validate) {
        auto s=init_picture(color0);
        const auto mark=[&] { emit_mark(s,color1,0,0); };
        unsigned first_slot=0,last_slot=0;
        for(unsigned i=0;i<count;++i) {
            if(i) emit_mark(s,color1,20+i*2,12);
            if(i%8==1) upload(palette); // unrelated partial-channel upload into the later palette's source word
            const auto slot=clut(palette+(i%8==1 ? 0 : 32+32*(i%2)));
            if(i==1) first_slot=slot;
            last_slot=slot;
        }
        if(validate) {
            mark();
            const auto alias=clut(disp); // must see a native write not yet published in the optimized leg
            // From base block 31, CSM2 selects the following logical page,
            // aliasing color (physical page 1), not just CBP's own page.
            const auto csm2=clut(overlap_base,true);
            mark();
            const auto depth=clut(zpage*32); // observes exact Z via its packed native memory
            mark();
            upload(disp); // a masked overlap cannot bypass the native-color publication
            const auto after_upload=clut(disp);
            mark();
            // Packed save must see an outstanding native write after a
            // disjoint palette at the end of the previous submit.
            clut(palette+32);
            const auto before=packed_export_passes;
            submit(); post::drain();
            const auto passes=packed_export_passes-before;
            need(eager ? passes>=count : passes<count/2,"disjoint work did not remove native packed export passes");
            const auto entry=[&](unsigned slot) {
                unsigned word{};
                need(read_back(g_clut,sizeof word,&word,std::uint64_t(slot)*kClutEntries*4),"latched CLUT readback");
                return word;
            };
            const std::array palette_words{entry(first_slot),entry(last_slot),entry(alias),entry(csm2),entry(depth),entry(after_upload)};
            constexpr std::array expected{0x7d685e24u,source,color1,color0,z,0x92685e24u};
            if (palette_words!=expected) {
                std::cerr<<"packed palette words:";
                for (auto word:palette_words) std::cerr<<' '<<std::hex<<word;
                std::cerr<<std::dec<<'\n';
                need(false,"packed palette version, exact Z or CT24 lane changed");
            }
            std::vector<unsigned> vram,clut_readback;
            unsigned saved_scale{};
            read_state(vram,saved_scale,clut_readback);
            need(saved_scale==1 && vram[0]==color1 && vram[address32(0,10,22,12)/4]==color1,
                 "packed save missed a deferred scene writer");
            std::cout<<"PASS packed export frontier: "<<(eager?"eager":"disjoint")<<" exports="<<passes
                     <<"; indexed palette, exact Z, masked color upload and full state observer\n";
        } else {
            submit(); post::drain();
        }
    };
    const auto seed=[&] {
        wgpuQueueWriteBuffer(g_queue,g_vram,palette*256,&source,4);
        wgpuQueueWriteBuffer(g_queue,g_vram,(palette+32)*256,&source,4);
        wgpuQueueWriteBuffer(g_queue,g_vram,(palette+64)*256,&source,4);
        hw::source_memory_written();
    };
    seed(); batch(runs,true);
    if(!benchmark) return;
    seed();
    for(unsigned i=0;i<12;++i) batch(runs,false);
    wgpuDevicePoll(g_device,true,nullptr);
    for(unsigned i=0;i<48;++i) {
        const auto start=std::chrono::steady_clock::now();
        const auto exports=packed_export_passes;
        const auto draws=render_passes;
        const auto submits=queue_submits;
        batch(runs,false);
        const auto host=std::chrono::steady_clock::now();
        wgpuDevicePoll(g_device,true,nullptr);
        const auto complete=std::chrono::steady_clock::now();
        const auto ms=[](auto d) {return std::chrono::duration<double,std::milli>(d).count();};
        std::cout<<"EXPORT-SAMPLE "<<ms(host-start)<<' '<<ms(complete-start)<<' '
                 <<packed_export_passes-exports<<' '<<render_passes-draws<<' '<<queue_submits-submits<<'\n';
    }
}
}
}
