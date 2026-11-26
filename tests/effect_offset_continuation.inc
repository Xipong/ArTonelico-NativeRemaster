// Real source frames, allocator/page refs and all architectural side effects
// survive admitted retirement, including a yield in the extra-image writer.
static void offset_continuation(const ps2::Cpu &entry,const ps2::Cpu &original,
        const std::vector<std::uint8_t> &before,unsigned buffer,unsigned end,const std::string &path) {
    using namespace ps2;
    namespace graph=at1_effect_graph_cut;
    const auto after=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    const auto reset=[&] {
        std::memcpy(g_ram,before.data(),before.size());graph::cancel();
        gen::heap_live=false;gen::heap_allocations=gen::heap_releases=0;
        gen::fixture_staged=gen::fixture_yield_projected=gen::fixture_yield_hse=gen::offset_yield=false;
    };
    const auto identical=[&](const Cpu &actual) {
        assert(actual.pc==original.pc && actual.budget==original.budget);
        assert(std::memcmp(actual.r,original.r,sizeof actual.r)==0);
        assert(std::memcmp(actual.f,original.f,sizeof actual.f)==0);
        assert(std::memcmp(&actual.vu0,&original.vu0,sizeof actual.vu0)==0);
        assert(std::memcmp(&actual.hi,&original.hi,sizeof actual.hi)==0);
        assert(std::memcmp(&actual.lo,&original.lo,sizeof actual.lo)==0);
        assert(actual.fcr31==original.fcr31 && actual.facc==original.facc && actual.sa==original.sa);
        assert(!gen::heap_live && gen::heap_allocations==1 && gen::heap_releases==1);
        assert(ld32(gen::queue)==end && !graph::pending());
        assert(std::memcmp(g_ram,after.data(),buffer)==0);
        assert(std::memcmp(g_ram+end,after.data()+end,kRamSize-end)==0);
    };
    reset();auto cut=entry;gen::fixture_staged=true;gen::unit_001F(cut,183,0);gen::fixture_staged=false;
    identical(cut);
    const auto retired=std::vector<std::uint8_t>(g_ram+buffer,g_ram+end);
    assert(std::memcmp(retired.data(),after.data()+buffer,retired.size())!=0);
    const auto name=path.substr(0,path.size()-std::string("-original.gif.bin").size())+"-cut.gif.bin";
    std::ofstream file(name,std::ios::binary);
    assert(file.write(reinterpret_cast<const char*>(retired.data()),retired.size()));
    reset();auto yielded=entry;gen::fixture_staged=true;gen::offset_yield=true;
    gen::unit_001F(yielded,183,0);gen::fixture_staged=false;
    assert(!gen::offset_yield && yielded.pc==(0x1118a0|kUnwind) && graph::pending());
    unsigned resumes=0;
    while (yielded.pc!=original.pc) {
        assert(++resumes<16);graph::after_dispatch(yielded,1,false);
        yielded.pc&=~kUnwind;graph::before_dispatch(yielded,1,false);
        const auto pc=yielded.pc;
        if (pc>=0x110000 && pc<0x114000) gen::unit_0004(yielded,gen::entries_0004[(pc-0x110000)/4],0);
        else if (pc>=0x178000 && pc<0x17c000) gen::unit_001E(yielded,gen::entries_001E[(pc-0x178000)/4],0);
        else if (pc>=0x17c000 && pc<0x180000) gen::unit_001F(yielded,gen::entries_001F[(pc-0x17c000)/4],0);
        else { std::fprintf(stderr,"unexpected offset continuation %08x\n",pc);std::abort(); }
    }
    identical(yielded);
    assert(std::memcmp(g_ram+buffer,retired.data(),retired.size())==0);
    reset();auto refused=entry;gen::unit_001F(refused,183,0);identical(refused);
    assert(std::memcmp(g_ram+buffer,after.data()+buffer,end-buffer)==0);
}
