// Existing recipe fixture, exercised through every shared wave dispatch route.
// Hardware DMA and the host heap allocation itself are bounded in the harness;
// the AOT maintains the real page/arena records and context shadows.
static void continuation_test(const at1::effect_projection::Matrix &matrix, const char *artifacts,
                              unsigned source_mode, unsigned subtype=0) {
    using namespace ps2;
    assert(setenv("AT1_RENDER_TAIL_TRACE","17:17",1)==0);
    constexpr unsigned effect=0x18000, actor=0x13000, gp=0x40000, sp=0x1000000;
    // Vertical bands emit more packets for this deliberately nonsquare
    // fixture. Keep their scratch stream away from globals and source data.
    constexpr unsigned buffer=0x200000, capacity=0x80000, dispatch_table=0x9a0cb8, caller=0x1db8e8;
    constexpr unsigned shadow=0xc26520, page=gen::target>>5;
    constexpr unsigned page_counts=0xacd010, page_owner=0xacc810, arena_records=0xa7ca50;
    constexpr unsigned image=0xadf8a0, reference_page=80, stamps=0xc26120;
    const bool vertical=recipe::vertical_wave_mode(source_mode);
    assert(recipe::wave_mode(source_mode,subtype));
    assert(ld32(dispatch_table+source_mode*4)==(vertical ? 0x17f1b0u : source_mode==10 ? 0x17f21cu : 0x17f23cu));
    const unsigned branch_entry=vertical ? 190 : source_mode==10 ? 193 : 196;
    const auto calls=at1_effect_graph_cut::detail::wave_calls(vertical);
    const auto stem=std::string("mode")+std::to_string(source_mode)+(source_mode==10 ? "-subtype"+std::to_string(subtype) : "");
    auto setup=[&](std::uint64_t flags, std::uint8_t alpha, std::int8_t count=0) {
        Snapshot input;
        put(input.effect,20,source_mode); put(input.effect,24,subtype);
        put(input.effect,44,count);
        put(input.effect,256,flags);
        put(input.actor,119,alpha);
        std::memcpy(g_ram+effect,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        std::memset(g_ram+shadow,0x55,120);
        std::memset(g_ram+buffer,0x7a,capacity);
        st32(gen::queue,buffer); st32(gen::queue+48,0);
        st32(0xd01850,gen::queue);
        st8(gp-26616,1); st8(gp-26615,(flags>>9)&1);
        st16(gp-26614,256); st16(gp-26612,256); st8(gp-26610,8); st8(gp-26609,8);
        st16(gp-26608,1); st16(gp-26606,31); st16(gp-26604,19); st16(gp-26602,610); st16(gp-26600,411);
        st32(gen::arena_head-4,0x100000);
        st32(gen::arena_head+4,page*2048); st32(gen::arena_head+8,0);
        st32(gen::arena_head+12,0); st32(gen::arena_head+16,gen::arena_head);
        st32(gp-17204,0); st32(gp-17208,page); st32(gp-17192,gen::target);
        st16(page_counts+2*page,0);
        st32(page_owner+4*page,0x1234);
        st32(arena_records+4*page,0);
        // Already resident image 11: two page-reference stamps on paint.
        st32(image,reference_page*32); st16(image+26,64); st16(image+16,0);
        st32(gp-17172,35); st16(stamps+2*reference_page,0); st16(stamps+2*(reference_page+1),0);
        gen::heap_live=false; gen::heap_allocations=gen::heap_releases=0;
        Cpu c{}; c.budget=1000000;
        std::memcpy(c.vu0.vf+20,&matrix,sizeof(matrix));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        c.vu0.status=0x620; // carry incoming sticky bits through reused operations
        for (unsigned i=16;i<=23;++i) c.r[i].d[0]=0xfeed012345670000ULL+i;
        c.r[30].d[0]=0xdead0000beef7130ULL;
        c.f[20]=0xc0000000; c.f[21]=0x40000000;
        set32(c.r[4],effect); set32(c.r[16],effect); set32(c.r[28],gp); set32(c.r[29],sp);
        st64(sp,c.r[30].d[0]); st64(sp+8,caller);
        return std::pair{c,input};
    };
    constexpr std::uint64_t upper=0x1000000000000000ULL;
    const auto exit=[&](const Cpu &actual,const Cpu &entry,unsigned expected_sp) {
        assert(actual.pc==caller && actual.r[31].d[0]==caller && actual.r[29].d[0]==expected_sp);
        assert(actual.r[16].d[0]==entry.r[30].d[0]);
        for (unsigned i=17;i<=23;++i) assert(actual.r[i].d[0]==entry.r[i].d[0]);
        assert(actual.r[28].d[0]==entry.r[28].d[0] && actual.r[30].d[0]==entry.r[30].d[0]);
        assert(actual.f[20]==entry.f[20] && actual.f[21]==entry.f[21]);
        assert(actual.budget<entry.budget);
    };
    // Active middle paint; a skip with only the visible gameplay writes
    // leaves genuine allocator and guest render-shadow state different.
    auto [original,input]=setup(upper|0x1517,83);
    const auto original_entry=original;
    gen::unit_001F(original,branch_entry,0);
    exit(original,original_entry,sp+16);
    assert(ld32(effect+88)==0 && ld32(effect+56)==0 && ld64(effect+256)==(upper|0x1553));
    assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
    assert(ld32(gen::queue)>buffer && ld8(buffer)!=0x7a);
    assert(gen::heap_allocations==1 && gen::heap_releases==1 && !gen::heap_live);
    assert(ld32(gen::arena_head+12)==0 && ld32(gen::arena_head+16)==gen::arena_head);
    assert(ld16(page_counts+2*page)==0 && ld32(page_owner+4*page)==0);
    assert(ld32(arena_records+4*page)==gen::heap_node);
    assert(ld32(gp-17204)==page+16);
    assert(ld16(stamps+2*reference_page)==35 && ld16(stamps+2*(reference_page+1))==35);
    assert(ld32(gp-17172)==37);
    for (const unsigned offset : {20,24,28,52}) assert(ld32(shadow+offset)==0);
    // The final source setter restores the full scene box, intersected
    // with the initialized global clip, rather than a zero-sized fixture.
    assert(ld32(shadow+32)==639 && ld32(shadow+36)==447);
    assert(ld32(shadow+44)==0x55555555 && ld32(shadow+48)==0x55555555); // blend 1 does not rewrite TEXA
    assert(ld32(shadow+40)==0x55555555); // dispatcher bracket is off

    auto [skipped,_]=setup(upper|0x1517,83);
    const auto skipped_entry=skipped;
    st32(effect+88,0); st32(effect+56,0); st8(effect+256,83);
    gen::unit_001F(skipped,197,0); // deliberate negative control, not a replacement
    exit(skipped,skipped_entry,sp+16);
    assert(!gen::heap_allocations && !gen::heap_releases && ld32(gp-17204)==0);
    assert(ld32(page_owner+4*page)==0x1234 && ld32(arena_records+4*page)==0);
    assert(ld32(gp-17172)==35 && ld32(stamps+2*reference_page)==0);
    for (const unsigned offset : {20,24,28,32,36,40,44,48,52}) assert(ld32(shadow+offset)==0x55555555);
    assert(ld32(gen::queue)==buffer && ld8(buffer)==0x7a);
    assert(skipped.budget>original.budget);

    // Real flags from the eight captured preauthor calls; actor/heap inputs
    // here are still the synthetic controlled AOT fixture, not a save replay.
    constexpr auto observed_flags=at1_effect_graph_cut::observed_flags;
    auto [observed,observed_input]=setup(observed_flags,83,3);
    const auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    const auto observed_entry=observed;
    gen::unit_001F(observed,branch_entry,0);
    exit(observed,observed_entry,sp+16);
    assert(ld64(effect+256)==observed_flags && ld32(effect+88)==17 && ld32(effect+56)==7);
    assert(std::memcmp(g_ram+actor,observed_input.actor.data(),observed_input.actor.size())==0);
    assert(gen::heap_allocations==3 && gen::heap_releases==3 && !gen::heap_live);
    assert(ld32(gp-17172)==41 && ld16(stamps+2*reference_page)==39);
    assert(ld32(gen::queue)>buffer && ld32(shadow+40)==0x55555555);
    const unsigned end=ld32(gen::queue);
    assert(end<=buffer+capacity);
    const auto after=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    auto cut=observed_entry;
    std::memcpy(g_ram,before.data(),before.size());
    gen::heap_allocations=gen::heap_releases=0;
    gen::fixture_staged=true;
    gen::unit_001F(cut,branch_entry,0);
    gen::fixture_staged=false;
    exit(cut,observed_entry,sp+16);
    assert(cut.pc==observed.pc && cut.budget==observed.budget);
    assert(cut.fcr31==observed.fcr31 && cut.facc==observed.facc && cut.sa==observed.sa);
    assert(std::memcmp(cut.r,observed.r,sizeof cut.r)==0 && std::memcmp(cut.f,observed.f,sizeof cut.f)==0);
    assert(std::memcmp(&cut.hi,&observed.hi,sizeof cut.hi)==0 && std::memcmp(&cut.lo,&observed.lo,sizeof cut.lo)==0);
    assert(std::memcmp(cut.vu0.vf,observed.vu0.vf,sizeof cut.vu0.vf)==0);
    assert(gen::heap_allocations==3 && gen::heap_releases==3 && !gen::heap_live);
    assert(ld32(gen::queue)==end && std::memcmp(g_ram,after.data(),buffer)==0);
    assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
    assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)!=0);
    auto write=[&](const char *name,const std::uint8_t *bytes) {
        std::ofstream out(std::string(artifacts)+"/"+stem+"-"+name,std::ios::binary);
        assert(out.write(reinterpret_cast<const char*>(bytes+buffer),end-buffer));
    };
    write("original.gif.bin",after.data());
    const auto synchronous_packets=std::vector<std::uint8_t>(g_ram+buffer,g_ram+end);
    // The native SurfaceDraw and the reusable architectural result have
    // the same source inputs as the original EE branch.
    auto res=resources();
    auto src=source(res);
    src.projection=matrix;
    auto model=recipe::read_wave(observed_input.effect,observed_input.actor);
    assert(model);
    recipe::ProjectionBatch projection;
    auto group=recipe::compile_wave(*model,src,&projection);
    assert(group && !projection.waves.empty());
    gen::fixture_trace_frame=17;
    const auto check_state=[&](const Cpu &actual) {
        assert(actual.pc==cut.pc && actual.budget==cut.budget);
        assert(std::memcmp(actual.r,cut.r,sizeof cut.r)==0 && std::memcmp(actual.f,cut.f,sizeof cut.f)==0);
        assert(std::memcmp(&actual.vu0,&cut.vu0,sizeof cut.vu0)==0);
        assert(actual.fcr31==cut.fcr31 && actual.facc==cut.facc && actual.sa==cut.sa);
        assert(std::memcmp(&actual.hi,&cut.hi,sizeof cut.hi)==0 && std::memcmp(&actual.lo,&cut.lo,sizeof cut.lo)==0);
        assert(gen::heap_allocations==3 && gen::heap_releases==3 && !gen::heap_live);
        assert(ld32(gen::queue)==end && std::memcmp(g_ram+buffer,synchronous_packets.data(),end-buffer)==0);
        assert(std::memcmp(g_ram,after.data(),buffer)==0);
        assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
    };
    unsigned reused=0;
    enum class Refusal { none, matrix, vertex };
    for (const auto refusal : {Refusal::none,Refusal::matrix,Refusal::vertex}) {
        auto candidate=observed_entry;
        std::memcpy(g_ram,before.data(),before.size());
        gen::heap_allocations=gen::heap_releases=0;
        gen::fixture_projection=projection;
        if (refusal==Refusal::matrix) gen::fixture_projection.matrix[0][0]+=1.f;
        if (refusal==Refusal::vertex) for (auto &wave:gen::fixture_projection.waves)
            for (auto &strip:wave) for (auto &vertex:strip) vertex.local[3]=0;
        gen::fixture_staged=true;
        gen::unit_001F(candidate,branch_entry,0);
        gen::fixture_staged=false;
        check_state(candidate);
        const auto &proof=gen::fixture_projection_proof;
        if (refusal==Refusal::none) {
            reused=proof.projected_vertices;
            assert(reused==2*proof.wave_writes && reused>0 && !proof.projection_misses);
            write("projection-reuse.gif.bin",g_ram);
        } else {
            assert(!proof.projected_vertices && proof.projection_misses==reused);
        }
    }
    auto yielded=observed_entry;
    std::memcpy(g_ram,before.data(),before.size());
    gen::heap_allocations=gen::heap_releases=0;
    gen::fixture_projection=projection;
    gen::fixture_staged=gen::fixture_yield_projected=true;
    gen::unit_001F(yielded,branch_entry,0);
    gen::fixture_staged=false;
    namespace graph=at1_effect_graph_cut;
    assert(!gen::fixture_yield_projected && yielded.pc==((vertical ? 0x17bd10u : 0x17c128u)|kUnwind) && graph::pending());
    const auto resume=[&](unsigned pc,unsigned slot,unsigned stack,bool unit_e=false) {
        assert((yielded.pc&~kUnwind)==pc && yielded.r[29].w[0]==stack);
        graph::after_dispatch(yielded,1,false);
        yielded.pc&=~kUnwind;
        graph::before_dispatch(yielded,1,false);
        if (unit_e) gen::unit_001E(yielded,slot,0);
        else gen::unit_001F(yielded,slot,0);
    };
    resume(vertical ? 0x17bd10 : 0x17c128,vertical ? 370 : 3,sp-1792,vertical);
    resume(calls.wrapper_return,vertical ? 331 : 332,sp-1584,true);
    resume(0x17e7ac,163,sp-1456);
    resume(0x17f24c,197,sp);
    exit(yielded,observed_entry,sp+16);
    assert(!graph::pending());
    check_state(yielded);
    assert(gen::fixture_projection_proof.projected_vertices==reused && !gen::fixture_projection_proof.projection_misses);
    gen::fixture_trace_frame=0;
    auto pre_store=observed_entry;
    std::memcpy(g_ram,before.data(),before.size());
    gen::heap_allocations=gen::heap_releases=0;
    gen::fixture_staged=gen::fixture_skip_projector=true;
    gen::unit_001F(pre_store,branch_entry,0);
    gen::fixture_staged=gen::fixture_skip_projector=false;
    exit(pre_store,observed_entry,sp+16);
    const auto pre_end=ld32(gen::queue);
    assert(pre_end>buffer && pre_end<end && pre_store.budget>=observed.budget);
    assert(gen::heap_allocations==3 && gen::heap_releases==3 && !gen::heap_live);
    assert(ld32(gp-17172)==41 && ld16(stamps+2*reference_page)==39);
    assert(std::memcmp(g_ram+effect,after.data()+effect,observed_input.effect.size())==0);
    assert(std::memcmp(g_ram+actor,after.data()+actor,observed_input.actor.size())==0);
    assert(std::memcmp(g_ram+shadow,after.data()+shadow,120)==0);
    {
        std::ofstream out(std::string(artifacts)+"/"+stem+"-pre-store-cut.gif.bin",std::ios::binary);
        assert(out.write(reinterpret_cast<const char*>(g_ram+buffer),pre_end-buffer));
    }
    // The same supported call with no staged decision is the uncut baseline.
    // A staged boolean alone may not authorize an otherwise identical foreign
    // flags word (the changed upper bit never affects this legacy fixture).
    for (const bool foreign : {false,true}) {
        auto refusal=observed_entry;
        std::memcpy(g_ram,before.data(),before.size());
        if (foreign) st64(effect+256,observed_flags^(std::uint64_t{1}<<62));
        gen::heap_allocations=gen::heap_releases=0;
        gen::fixture_skip_projector=true;
        gen::fixture_staged=foreign;
        gen::unit_001F(refusal,branch_entry,0);
        gen::fixture_staged=gen::fixture_skip_projector=false;
        assert(ld32(gen::queue)==end);
        assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)==0);
    }
    auto [observed_skip,skip_input]=setup(observed_flags,83,3);
    const auto observed_skip_entry=observed_skip;
    // The exact live word already ends in 0x80, so the original low-byte
    // store is value-idempotent. Successful staging alone does not close
    // the other differences even in this narrower branch.
    gen::unit_001F(observed_skip,197,0);
    exit(observed_skip,observed_skip_entry,sp+16);
    assert(std::memcmp(g_ram+effect,skip_input.effect.data(),skip_input.effect.size())==0);
    assert(!gen::heap_allocations && !gen::heap_releases && ld32(gp-17172)==35);
    assert(ld16(stamps+2*reference_page)==0 && ld32(gen::queue)==buffer);
    assert(ld32(shadow+20)==0x55555555 && ld32(shadow+52)==0x55555555);

    // No host RAII scope is alive below. Only the captured original CALL
    // chain may recover the receipt after the budget unwind.
    {
        namespace graph=at1_effect_graph_cut;
        auto [live,_input]=setup(observed_flags,83,3);
        set32(live.r[5],vertical ? 0 : 1); // source axis argument at 0x17f244
        assert(graph::can_begin(live));
        assert(!graph::can_begin(live,graph::Author::mode5));
        set32(live.r[5],vertical ? 1 : 0);
        assert(!graph::can_begin(live)); // a staged mode may not borrow the other axis
        set32(live.r[5],vertical ? 0 : 1);
        graph::stage_guest(1);
        { graph::Scoped pending(live,true,true); }
        assert(!graph::can_begin(live));
        constexpr auto main=sp-1456, wrapper=main-128, projected=wrapper-208-112;
        st64(main+1440,0x17f24c); st64(main+1408,effect);
        st64(wrapper+104,0x17e7ac);
        st64(projected+104,calls.projected_return); st64(projected+112+168,calls.wrapper_return);
        const auto packet=kScratchpadBase+0x210;
        const auto emit_tag=[](const Cpu& cpu,std::uint32_t cursor,std::uint64_t regs) {
            Reg128 source{};
            source.d[0]=graph::wave_tag;
            source.d[1]=regs;
            st128(cursor&~15u,graph::projected_wave_tag(cpu,source,cursor));
            assert(ld64(cursor&~15u)==graph::wave_tag && source.d[1]==regs);
        };
        set32(live.r[29],projected);
        set32(live.r[31],calls.projected_return);
        live.pc=0x15806c|kUnwind;
        graph::after_dispatch(live,1,false);
        live.pc&=~kUnwind;
        graph::before_dispatch(live,1,true); // original guest IRQ cannot inherit the cut
        emit_tag(live,packet+7,graph::wave_regs);
        assert(ld64(packet+8)==graph::wave_regs);
        graph::before_dispatch(live,2,false); // another guest thread uses the same machine Cpu
        emit_tag(live,packet+7,graph::wave_regs);
        assert(ld64(packet+8)==graph::wave_regs);
        graph::before_dispatch(live,1,false);
        auto unrelated=live;
        emit_tag(unrelated,packet+7,graph::wave_regs); // same values, wrong CPU owner
        assert(ld64(packet+8)==graph::wave_regs);
        st64(main+1408,effect+8);
        emit_tag(live,packet+7,graph::wave_regs); // foreign nested call
        assert(ld64(packet+8)==graph::wave_regs);
        st64(main+1408,effect);
        emit_tag(live,packet+7,graph::wave_regs^1u);
        assert(ld64(packet+8)==(graph::wave_regs^1u));
        st64(projected+104,graph::detail::wave_calls(!vertical).projected_return);
        emit_tag(live,packet+7,graph::wave_regs);
        assert(ld64(packet+8)==graph::wave_regs); // opposite axis cannot inherit this receipt
        st64(projected+104,0x17b62c);
        emit_tag(live,packet+7,graph::wave_regs);
        assert(ld64(packet+8)==graph::wave_regs); // mode-5-only projected surface
        st64(projected+104,calls.projected_return);
        emit_tag(live,packet+7,graph::wave_regs);
        assert(ld64(packet+8)==graph::detail::no_kick(graph::wave_regs,6));
        set32(live.r[29],wrapper-144); st64(wrapper-144+120,0x17ad90);
        assert(graph::hse_regs(live,graph::hse_quad_regs)!=graph::hse_quad_regs);
        set32(live.r[29],wrapper-96); st64(wrapper-96+88,0x17ad00); set32(live.r[31],0x17b324);
        assert(graph::clear_address(live,5)==13);
        set32(live.r[29],sp);
        graph::finish(live,graph::Author::mode5);
        assert(graph::pending());
        graph::finish(live);
        assert(graph::can_begin(live));
        { graph::Scoped new_layout(live,true,true); }
        gs::authored_scene::invalidate_layout();
        graph::after_dispatch(live,-1,false);
        graph::before_dispatch(live,-1,false);
        set32(live.r[29],wrapper-96);
        assert(graph::clear_address(live,5)==5);
        set32(live.r[29],sp);
        assert(graph::can_begin(live)); // stale ownership was dropped
    }

    // Original transparent middle performs the gameplay writes even when
    // no paint is produced. The only changed input between these controls
    // is dispatcher bit 14; enter through the real top-level dispatch.
    for (const auto bracket : {false,true}) {
        auto [c,in]=setup(upper|0x1517|(bracket ? 0x4000 : 0),0);
        c.r[16].d[0]=c.r[30].d[0];
        c.r[31].d[0]=caller;
        const auto entry=c;
        gen::unit_001F(c,183,0);
        exit(c,entry,sp);
        assert(ld32(effect+88)==0 && ld32(effect+56)==0 && ld64(effect+256)==(upper|0x1500|(bracket ? 0x4000 : 0)));
        assert(std::memcmp(g_ram+actor,in.actor.data(),in.actor.size())==0);
        assert(!gen::heap_allocations && !gen::heap_releases);
        if (bracket) assert(ld32(gen::queue)==buffer+64 && ld32(shadow+40)==0);
        else assert(ld32(gen::queue)==buffer && ld32(shadow+40)==0x55555555);
    }
}

static void wave_family_continuation_test(const at1::effect_projection::Matrix &matrix, const char *artifacts) {
    for (const auto mode : {3u,4u,10u,12u,17u,18u,19u,20u,21u}) {
        continuation_test(matrix,artifacts,mode);
        if (mode==10) continuation_test(matrix,artifacts,mode,1);
    }
    std::puts("wave family: 10 source dispatches preserve CPU, RAM, allocator, state and resumed projection");
}
