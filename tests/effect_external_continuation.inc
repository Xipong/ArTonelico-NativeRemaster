// Execute production retirement through real source frames and generated
// continuation tables. Only the render admission and transport are fixtures.
void external_continuation(Resources &resources,const Matrix &matrix,const char *artifacts) {
    namespace graph=ps2::at1_effect_graph_cut;
    unsigned cases=0,resumed=0;
    for (bool projected:{false,true}) for (bool half:{false,true})
    for (bool linear:{false,true}) for (bool expires:{false,true}) {
        auto in=input();
        in.actor.flags=projected ? 32 : 0;
        in.actor.material.rgba[3]=72;
        in.actor.sx=.75f; in.actor.sy=1.25f;
        in.state.life=expires ? 0 : 30;
        if (half) in.flags|=1u<<9;
        install(in,resources.pose,linear);
        st8(gp-26616,1);
        recipe::Source source{{1728*16,1824*16,640,448},true,{},matrix,&resources,
            Resources::get_pose,Resources::get_image};
        source.linear=linear;
        source.scene_encoding=model::Surface::Encoding::rgb5a1;
        const auto group=recipe::compile_external(in,source);
        assert(group && group->surfaces.size()==(expires ? 2 : 3));
        Cpu entry{};entry.budget=10000000;
        std::memcpy(entry.vu0.vf+20,&matrix,sizeof matrix);
        entry.vu0.vf[0].w[3]=0x3f800000;entry.vu0.status=0x620;
        set32(entry.r[4],effect);set32(entry.r[16],effect);set32(entry.r[28],gp);
        set32(entry.r[29],sp);set32(entry.r[31],0x1db8e8);
        const auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        const auto initial_state=gen::state;
        const auto reset=[&] {
            std::memcpy(g_ram,before.data(),before.size());graph::cancel();
            gen::events.clear();gen::environments.clear();gen::fans.clear();gen::hse_packets.clear();
            gen::consumers.clear();gen::painted.clear();gen::releases.clear();
            gen::flushes=gen::point_releases=0;gen::fixture_staged=false;gen::yield_at=0;
            gen::state=initial_state;
        };
        reset();auto original=entry;gen::unit_001F(original,183,0);
        const unsigned end=ld32(queue);
        assert(original.pc==0x1db8e8 && original.r[29].w[0]==sp && end>sink && end<sink+0x80000);
        const auto after=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        const auto events=gen::events;
        const auto releases=gen::releases;
        const auto flushes=gen::flushes,point_releases=gen::point_releases;
        const auto identical=[&](const Cpu &actual) {
            assert(actual.pc==original.pc && actual.budget==original.budget);
            assert(std::memcmp(actual.r,original.r,sizeof actual.r)==0);
            assert(std::memcmp(actual.f,original.f,sizeof actual.f)==0);
            assert(std::memcmp(&actual.vu0,&original.vu0,sizeof actual.vu0)==0);
            assert(std::memcmp(&actual.hi,&original.hi,sizeof actual.hi)==0);
            assert(std::memcmp(&actual.lo,&original.lo,sizeof actual.lo)==0);
            assert(actual.fcr31==original.fcr31 && actual.facc==original.facc && actual.sa==original.sa);
            assert(gen::events==events && gen::releases==releases && gen::flushes==flushes &&
                gen::point_releases==point_releases && point_releases==unsigned(expires));
            assert(ld32(queue)==end && !graph::pending());
            assert(std::memcmp(g_ram,after.data(),sink)==0);
            assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
        };
        const auto stem=std::string(artifacts)+"/external-"+std::to_string(cases);
        const auto write=[&](const char *suffix,const std::uint8_t *bytes) {
            std::ofstream out(stem+suffix,std::ios::binary);
            assert(out.write(reinterpret_cast<const char*>(bytes+sink),end-sink));
        };
        write("-original.gif.bin",after.data());
        reset();auto cut=entry;gen::fixture_staged=true;gen::unit_001F(cut,183,0);gen::fixture_staged=false;
        identical(cut);
        const auto retired=std::vector<std::uint8_t>(g_ram+sink,g_ram+end);
        assert(std::memcmp(retired.data(),after.data()+sink,retired.size())!=0);
        write("-cut.gif.bin",g_ram);
        const unsigned final_pc=projected ? 0x158040 : 0x111ac0;
        std::vector<unsigned> yields{0x33d8c8,final_pc};
        if (!expires) { yields.push_back(0x12671c);yields.push_back(0x306888); }
        for (const auto yield_pc:yields) {
            reset();auto yielded=entry;gen::fixture_staged=true;gen::yield_at=yield_pc;
            gen::unit_001F(yielded,183,0);gen::fixture_staged=false;
            assert(!gen::yield_at && yielded.pc==(yield_pc|kUnwind) && graph::pending());
            graph::after_dispatch(yielded,1,false);yielded.pc&=~kUnwind;
            const auto probe=[&](const Cpu &cpu) {
                Reg128 tag{};tag.d[0]=graph::wave_tag;tag.d[1]=graph::wave_regs;
                if (yield_pc==0x33d8c8) return graph::clear_address(cpu,5)!=5;
                if (yield_pc==0x12671c) return graph::hse_regs(cpu,graph::hse_sprite_regs)!=graph::hse_sprite_regs;
                if (yield_pc==0x306888) return graph::external_regs(cpu,0x53)!=0x53;
                if (yield_pc==0x158040) return graph::projected_wave_tag(cpu,tag,0).d[1]!=tag.d[1];
                return graph::special_surface_tag(cpu,tag).d[1]!=tag.d[1];
            };
            // A matching packet template cannot lend ownership to another
            // CPU, handler or guest thread at this exact shared writer.
            auto foreign=yielded;graph::before_dispatch(foreign,1,false);assert(!probe(foreign));
            graph::before_dispatch(yielded,1,true);assert(!probe(yielded));
            graph::before_dispatch(yielded,2,false);assert(!probe(yielded));
            graph::before_dispatch(yielded,1,false);assert(probe(yielded));
            const auto owner=graph::detail::continuation.owner;
            ++graph::detail::continuation.owner;assert(!probe(yielded));graph::detail::continuation.owner=owner;
            unsigned steps=0;
            while (yielded.pc!=original.pc) {
                assert(++steps<24);
                const auto pc=yielded.pc;
                if (pc>=0x110000 && pc<0x114000) gen::unit_0004(yielded,gen::entries_0004[(pc-0x110000)/4],0);
                else if (pc>=0x124000 && pc<0x128000) gen::unit_0009(yielded,gen::entries_0009[(pc-0x124000)/4],0);
                else if (pc>=0x158000 && pc<0x15c000) gen::unit_0016(yielded,gen::entries_0016[(pc-0x158000)/4],0);
                else if (pc>=0x178000 && pc<0x17c000) gen::unit_001E(yielded,gen::entries_001E[(pc-0x178000)/4],0);
                else if (pc>=0x17c000 && pc<0x180000) gen::unit_001F(yielded,gen::entries_001F[(pc-0x17c000)/4],0);
                else if (pc>=0x180000 && pc<0x184000) gen::unit_0020(yielded,gen::entries_0020[(pc-0x180000)/4],0);
                else if (pc>=0x304000 && pc<0x308000) gen::unit_0081(yielded,gen::entries_0081[(pc-0x304000)/4],0);
                else if (pc>=0x33c000 && pc<0x340000) gen::unit_008F(yielded,gen::entries_008F[(pc-0x33c000)/4],0);
                else { std::fprintf(stderr,"unexpected external continuation %08x\n",pc);std::abort(); }
                graph::after_dispatch(yielded,1,false);yielded.pc&=~kUnwind;
                graph::before_dispatch(yielded,1,false);
            }
            identical(yielded);
            assert(std::memcmp(g_ram+sink,retired.data(),retired.size())==0);
            ++resumed;
        }
        reset();auto refused=entry;gen::unit_001F(refused,183,0);identical(refused);
        assert(std::memcmp(g_ram+sink,after.data()+sink,end-sink)==0);
        ++cases;
    }
    std::printf("external source retirement: %u routes, %u resumed writers, identical guest state and ordered releases\n",cases,resumed);
}
