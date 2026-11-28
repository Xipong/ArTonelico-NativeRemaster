// Execute both original mode-5 calls on actual sliced retail AOT. The host
// heap primitive and DMA submission are explicit boundaries; the original
// VRAM allocator, page references, HSE writer and GS shadows still execute.
static void mode5_continuation_test(Resources &res,recipe::Source src,const char *artifacts) {
    using namespace ps2;
    namespace graph=at1_effect_graph_cut;
    constexpr unsigned effect=0x18000,actor=0x13000,gp=0x40000,sp=0x1000000;
    constexpr unsigned buffer=0x200000,capacity=0x100000,caller=0x1db8e8;
    constexpr unsigned shadow=0xc26520,page=gen::target>>5;
    constexpr unsigned page_counts=0xacd010,page_owner=0xacc810,arena_records=0xa7ca50;
    constexpr unsigned image=0xadf8a0,reference_page=80,stamps=0xc26120;
    assert(ld32(0x9a0cb8+5*4)==0x17f1a0);
    mode5_tim(res);
    std::memcpy(g_ram+0x15000,res.bytes.data(),res.bytes.size());
    assert(setenv("AT1_RENDER_TAIL_TRACE","17:17",1)==0);
    const auto setup=[&](bool half) {
        auto input=mode5_snapshot();
        put(input.effect,256,std::uint64_t{0x1000000000000517}|(half ? 0x200u : 0));
        std::memcpy(g_ram+effect,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        std::memset(g_ram+shadow,0x55,120);std::memset(g_ram+buffer,0x7a,capacity);
        st32(gen::queue,buffer);st32(gen::queue+48,0);st32(0xd01850,gen::queue);
        st8(gp-26616,1);st8(gp-26615,half ? 1 : 0);
        st16(gp-26614,256);st16(gp-26612,256);st8(gp-26610,8);st8(gp-26609,8);
        st16(gp-26608,1);st16(gp-26606,31);st16(gp-26604,19);st16(gp-26602,610);st16(gp-26600,411);
        st32(gen::arena_head-4,0x100000);st32(gen::arena_head+4,page*2048);st32(gen::arena_head+8,0);
        st32(gen::arena_head+12,0);st32(gen::arena_head+16,gen::arena_head);
        st32(gp-17204,0);st32(gp-17208,page);st32(gp-17192,gen::target);
        st16(page_counts+2*page,0);st32(page_owner+4*page,0x1234);st32(arena_records+4*page,0);
        st32(image,reference_page*32);st16(image+26,64);st16(image+16,0);
        st32(gp-17172,35);st16(stamps+2*reference_page,0);st16(stamps+2*(reference_page+1),0);
        gen::heap_live=false;gen::heap_allocations=gen::heap_releases=0;
        Cpu c{};c.budget=1000000;
        std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);c.vu0.status=0x620;
        for (unsigned i=16;i<=23;++i) c.r[i].d[0]=0xfeed012345670000ULL+i;
        c.r[30].d[0]=0xdead0000beef7130ULL;c.f[20]=0xc0000000;c.f[21]=0x40000000;
        set32(c.r[4],effect);set32(c.r[16],effect);set32(c.r[28],gp);set32(c.r[29],sp);
        set32(c.r[5],0x1234); // mode 5 has no mode-17-only a1=1 requirement
        st64(sp,c.r[30].d[0]);st64(sp+8,caller);
        graph::cancel();gen::fixture_projection={};gen::fixture_projection_proof={};
        gen::fixture_staged=gen::fixture_yield_projected=gen::fixture_skip_projector=false;
        gen::fixture_trace_frame=17;
        return c;
    };
    const auto cpu_equal=[](const Cpu &a,const Cpu &b) {
        assert(a.pc==b.pc && a.budget==b.budget && a.fcr31==b.fcr31 && a.facc==b.facc && a.sa==b.sa);
        assert(std::memcmp(a.r,b.r,sizeof a.r)==0 && std::memcmp(a.f,b.f,sizeof a.f)==0);
        assert(std::memcmp(&a.hi,&b.hi,sizeof a.hi)==0 && std::memcmp(&a.lo,&b.lo,sizeof a.lo)==0);
        assert(std::memcmp(&a.vu0,&b.vu0,sizeof a.vu0)==0);
    };
    for (const bool half:{false,true}) {
        const auto entry=setup(half);
        const auto input=recipe::read_mode5({g_ram+effect,264},{g_ram+actor,160});
        recipe::ProjectionBatch projection;
        assert(input && recipe::Compiler::compile(*input,src,&projection));
        assert(!projection.waves.empty() && projection.surfaces.size()==2 && projection.retained_strips);
        assert(graph::can_begin(entry,graph::Author::mode5));
        auto axisless=entry;
        set32(axisless.r[5],0); // Mode 5 must not become a shared wave even with a1=0.
        assert(!graph::can_begin(axisless));
        assert(graph::can_begin(axisless,graph::Author::mode5));
        auto original=entry;
        const auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        gen::unit_001F(original,188,0);
        assert(original.pc==caller && original.r[29].w[0]==sp+16);
        assert(gen::heap_allocations==2 && gen::heap_releases==2 && !gen::heap_live);
        assert(ld32(gp-17172)==39 && ld16(stamps+2*reference_page)==37);
        const unsigned end=ld32(gen::queue);
        assert(end>buffer && end<=buffer+capacity);
        const auto after=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        const auto restore=[&] {
            std::memcpy(g_ram,before.data(),before.size());
            gen::heap_live=false;gen::heap_allocations=gen::heap_releases=0;
            graph::cancel();gen::fixture_projection={};gen::fixture_projection_proof={};
        };
        const auto state_equal=[&](const Cpu &c) {
            cpu_equal(c,original);
            assert(gen::heap_allocations==2 && gen::heap_releases==2 && !gen::heap_live);
            assert(ld32(gen::queue)==end);
            assert(std::memcmp(g_ram,after.data(),buffer)==0);
            assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
            assert(!graph::pending());
        };
        restore();auto cut=entry;gen::fixture_staged=true;
        gen::unit_001F(cut,188,0);gen::fixture_staged=false;
        state_equal(cut);
        assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)!=0);
        assert(gen::fixture_projection_proof.clear_xyz==4 && gen::fixture_projection_proof.hse_tags==2);
        assert(gen::fixture_projection_proof.wave_writes>0);
        const auto cut_bytes=std::vector<std::uint8_t>(g_ram+buffer,g_ram+end);
        // The same native producer now supplies its cached arithmetic to the
        // real mode-5 source continuation. A mismatched matrix or vertex must
        // execute the original VU block with unchanged state and packet bytes.
        for (unsigned variant=0;variant<3;++variant) {
            restore();auto reused=entry;gen::fixture_staged=true;
            gen::fixture_projection=projection;
            if (variant==1) {
                gen::fixture_projection.matrix[0][0]+=1.f;
                for (auto &surface:gen::fixture_projection.surfaces) surface.matrix[0][0]+=1.f;
            }
            if (variant==2) {
                for (auto &wave:gen::fixture_projection.waves)
                    for (auto &strip:wave) for (auto &lane:strip) ++lane.local[0];
                for (auto &surface:gen::fixture_projection.surfaces)
                    for (auto &lane:surface.corners) ++lane.local[0];
            }
            gen::unit_001F(reused,188,0);gen::fixture_staged=false;
            state_equal(reused);
            assert(std::memcmp(g_ram+buffer,cut_bytes.data(),cut_bytes.size())==0);
            const auto &proof=gen::fixture_projection_proof;
            assert(proof.projected_vertices==(variant ? 0 : 2*projection.retained_strips));
            assert(bool(proof.projection_misses)==bool(variant));
        }
        if (!half) {
            const std::array<std::pair<const char*,const std::uint8_t*>,2> files{{
                {"mode5-original.gif.bin",after.data()+buffer},{"mode5-cut.gif.bin",g_ram+buffer}}};
            for (const auto &item:files) {
                std::ofstream out(std::string(artifacts)+"/"+item.first,std::ios::binary);
                assert(out.write(reinterpret_cast<const char*>(item.second),end-buffer));
            }
        }
        // A failed native decision must not retire a single original kick.
        restore();auto refused=entry;
        gen::unit_001F(refused,188,0);
        state_equal(refused);
        assert(std::memcmp(g_ram,after.data(),kRamSize)==0);
        // Resume after the first vertical band using only the real guest
        // stack. The original saved r17 is deliberately not the owner.
        restore();auto resumed=entry;gen::fixture_staged=gen::fixture_yield_projected=true;
        gen::fixture_projection=projection;
        gen::unit_001F(resumed,188,0);gen::fixture_staged=false;
        assert(!gen::fixture_yield_projected && resumed.pc==(0x17bd10|kUnwind) && graph::pending());
        const auto resume=[&](unsigned pc,unsigned slot,unsigned stack,bool unit_e) {
            assert((resumed.pc&~kUnwind)==pc && resumed.r[29].w[0]==stack);
            graph::after_dispatch(resumed,1,false);resumed.pc&=~kUnwind;
            graph::before_dispatch(resumed,1,false);
            if (unit_e) gen::unit_001E(resumed,slot,0);else gen::unit_001F(resumed,slot,0);
        };
        resume(0x17bd10,370,sp-3248-128-208,true);
        resume(0x17b07c,331,sp-3248-128,true);
        resume(0x17ec84,172,sp-3248,false);
        resume(0x17f1a8,189,sp,false);
        state_equal(resumed);
        assert(std::memcmp(g_ram+buffer,cut_bytes.data(),cut_bytes.size())==0);
        assert(gen::fixture_projection_proof.clear_xyz==4 && gen::fixture_projection_proof.hse_tags==2);
        assert(gen::fixture_projection_proof.projected_vertices==2*projection.retained_strips);
        assert(!gen::fixture_projection_proof.projection_misses);
        std::printf("mode5 continuation half=%u original_bytes=%u native_kicks_retired=%u reused_vertices=%u\n",
            unsigned(half),end-buffer,gen::fixture_projection_proof.wave_writes,
            gen::fixture_projection_proof.projected_vertices);
    }
}
