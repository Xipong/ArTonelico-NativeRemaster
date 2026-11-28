// CPU-only exact machine_state/caption policy + production Stream/Session.
// Later subsystems and unrelated cold-boot policies are controlled boundaries.
// No game boot, AOT, graphics, device, input, original saves, or package writes.
#include "at1_native_resources.hpp"
#include "gs/clut_comparators.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string_view>

static void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
namespace ps2 {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("unexpected watch"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected slow byte read"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("unexpected slow byte write"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected slow doubleword read"); }
void slow_ld128(std::uint32_t,Reg128 &) { throw std::runtime_error("unexpected slow quadword read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected slow read"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("unexpected slow write"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected decoder preemption"); }
struct Policy {
    std::uint32_t timeline{};
    bool active{};
    void cancel() { active=false; }
    bool state_requires_cold_boot() { return active; }
    bool enabled() { return active; }
    void reset_timeline(std::uint32_t generation) { check(generation>timeline,"timeline reused"); timeline=generation; }
};
namespace at1_desktop_pointer { Policy &session() { static Policy s; return s; } }
namespace at1_fastboot { Policy &session() { static Policy s; return s; } }
namespace at1_widescreen { Policy &session() { static Policy s; return s; } }
namespace at1_text { bool cold_boot_required{}; bool state_requires_cold_boot() { return cold_boot_required; } }
unsigned input_resets{};
void reset_native_input() { ++input_resets; }
// Capture and packet lifetimes need no renderer here. The dispatch invalidation
// is observable: a load must discard any matched code window before replacing RAM.
namespace at1_scene_capture { void retire_for_guest_reset(bool) {} }
namespace at1::native_packets { void reset() {} }
unsigned window_invalidations = 0;
void invalidate_window_instances() { ++window_invalidations; }
// Controlled dependencies of the verbatim native_labels_cold_boot helper.
// Exercise both an already active catalog and an environment-selected catalog
// that has not yet loaded, rather than stubbing out the production guard.
namespace at1_texture_labels {
bool cold_boot_required = false;
bool state_requires_cold_boot() { return cold_boot_required; }
}
namespace os {
std::string labels_environment;
std::string env(const char *name) {
    check(std::string_view(name) == "PS2_AT1_NATIVE_LABELS", "unexpected environment query");
    return labels_environment;
}
}
namespace gs {
namespace external { bool selected() { return false; } }
std::uint32_t timeline{};
std::uint32_t reset_source_timeline(std::uint64_t) { return ++timeline; }
ClutComparators comparators;
std::uint32_t palette{};
void state(state::Stream &s) { s.pod(palette); comparators.state(s); }
}
#define BOUNDARY(N) namespace N { void state(state::Stream &) {} }
BOUNDARY(kernel) BOUNDARY(hw) BOUNDARY(dmac) BOUNDARY(vu)
namespace vif {
void state(state::Stream &) {}
unsigned read(unsigned,unsigned) { return 0; }
}
std::uint8_t g_vu1_mem[sizeof(std::array<std::array<std::uint32_t,4>,1024>)]{};
namespace hip_scene {
void restore_legacy_parameters(const std::array<std::array<std::uint32_t,4>,1024> &,bool) {}
void source_state(state::Stream &) {}
}
BOUNDARY(ipu) BOUNDARY(gif) BOUNDARY(iop) BOUNDARY(sif)
void sync_vu_thread() {}
struct Event { int id; std::uint64_t at; std::function<void()> action; };
std::vector<Event> g_events;
std::function<void()> event_action(int,std::uint64_t) { throw std::runtime_error("unexpected event"); }
struct { bool rate_forced=false, pal=false; } g_options;
std::uint64_t g_base=0x1122334455667788ull, g_frames=0x100000002ull, g_iop_synced=0xabcdef01;
std::int64_t g_given=-12345;
// Generated verbatim from actual runtime source, constants included.
#include "production_machine_state.inc"

struct Capture : state::Writer {
    std::size_t cpu{}, ram{}, frame{};
    void bytes(void *data, std::size_t size) override {
        if (data == &g_cpu) cpu=out.size();
        if (data == g_ram) ram=out.size();
        if (data == &g_frames) frame=out.size();
        state::Writer::bytes(data,size);
    }
};
}
using namespace ps2;
static void write(const std::filesystem::path &p, const std::vector<std::uint8_t> &b) {
    std::ofstream f(p,std::ios::binary); f.write(reinterpret_cast<const char*>(b.data()),b.size()); check(bool(f),"write fixture");
}
int main(int argc,char **argv) { try {
    check(argc==4,"MODE BLOB OUT_OR_STATE");
    const std::string mode=argv[1]; const auto blob=std::filesystem::path(argv[2]);
    std::string why;
    if (mode!="prefix-missing" && mode!="timeline") check(at1_native_resources::session().configure(blob,at1_native_resources::kElfSha256,why),why.c_str());
    if (mode=="prefix" || mode=="prefix-missing") {
        std::ifstream f(argv[3],std::ios::binary);
        std::vector<std::uint8_t> b(12+8+4+64+64*24); f.read(reinterpret_cast<char*>(b.data()),b.size()); b.resize(f.gcount());
        try {
            state::Reader r(b.data(),b.size()); char magic[8]; r.bytes(magic,8); std::uint32_t v{}; r.pod(v); r.set_version(v);
            at1_native_resources::session().state(r); std::cout<<"accepted\n";
        } catch(const std::exception &) { std::cout<<"refused\n"; }
        return 0;
    }
    if (mode=="timeline") {
        auto select = [](std::uint32_t cld, std::uint32_t cbp, std::uint32_t palette) {
            if (gs::comparators.load(cld,cbp)) gs::palette=palette;
        };
        auto load = [](const auto &bytes) {
            state::Reader reader(bytes.data(),bytes.size()); machine_state(reader);
        };
        g_frames=10;select(2,11,0x1111);select(3,21,0x2211);
        Capture past;machine_state(past);
        g_frames=99;select(4,12,0x1212);select(5,22,0x2222);
        Capture future;machine_state(future);
        // The first restore reuses old guest time but does not serialize host generation.
        auto &pointer=at1_desktop_pointer::session();
        load(past.out);
        check(g_frames==10 && gs::palette==0x2211 && pointer.timeline==1,"rewind");
        select(4,11,0xbad);select(5,21,0xbad);
        check(gs::palette==0x2211,"CLD4/5 equal comparator changed the restored palette");
        select(4,12,0x3333);check(gs::palette==0x3333,"future CBP0 suppressed needed CLD4");
        select(5,22,0x4444);check(gs::palette==0x4444,"future CBP1 suppressed needed CLD5");
        // Same sequencing as quick F8: a tail short read mutates EE/GS, then
        // backup import must create a second timeline and restore both banks.
        load(future.out);
        auto partial=past.out;partial.resize(partial.size()-2);
        bool failed=false;
        try { load(partial); } catch(const std::runtime_error &) { failed=true; }
        check(failed && g_frames==10 && pointer.timeline==3,"partial restore did not retire pointer epoch");
        load(future.out);
        check(g_frames==99 && pointer.timeline==4 && gs::palette==0x2222,"rollback");
        select(4,12,0xbad);select(5,22,0xbad);
        check(gs::palette==0x2222,"rollback did not restore both comparators");
        load(future.out);
        check(pointer.timeline==5 && input_resets==5,"repeated load must not reuse host generation");
        const auto guarded=[&]{try{load(past.out);}catch(const std::runtime_error &){return true;}return false;};
        at1_widescreen::session().active=true;
        check(guarded(),"wide state guards removed");
        at1_widescreen::session().active=false;
        at1_text::cold_boot_required=true;
        check(guarded(),"native text state guards removed");
        at1_text::cold_boot_required=false;
        check(pointer.timeline==5 && input_resets==5,"refused load changed live pointer timeline");
        // Old bytes contain an exact palette but no CBP comparator evidence.
        auto legacy=future.out;legacy.erase(legacy.end()-16,legacy.end()-8);
        const std::uint32_t version=12;std::memcpy(legacy.data()+8,&version,4);
        load(legacy);
        check(gs::palette==0x2222 && pointer.timeline==6,"legacy palette/timeline");
        select(4,12,0x5555);check(gs::palette==0x5555,"legacy CBP0 inherited future state");
        select(5,22,0x6666);check(gs::palette==0x6666,"legacy CBP1 inherited future state");
        std::cout<<"state timeline, CLD4/5 and recovery PASS\n";
        return 0;
    }
    if (mode=="cold-boot-policy") {
        unsigned refused = 0;
        for (unsigned selection : {1u, 2u, 3u}) {
            at1_texture_labels::cold_boot_required = (selection & 1u) != 0;
            os::labels_environment = (selection & 2u) ? "fixture.at1labels" : "";
            auto expect_refusal = [&](state::Stream &stream) {
                try { machine_state(stream); }
                catch (const std::runtime_error &error) {
                    check(std::string_view(error.what()) ==
                        "native labels require process cold boot; memory cards unchanged",
                        "caption policy must refuse before any state reads");
                    ++refused;
                    return;
                }
                throw std::runtime_error("active caption policy accepted state IO");
            };
            Capture writer;
            expect_refusal(writer);
            check(writer.out.empty(), "caption refusal wrote a state prefix");
            // Any attempted read would throw the Stream truncation error instead.
            state::Reader reader(nullptr, 0);
            expect_refusal(reader);
        }
        at1_texture_labels::cold_boot_required = false;
        os::labels_environment.clear();
        Capture inactive;
        machine_state(inactive);
        check(!inactive.out.empty(), "inactive caption writer failed");
        std::cout << "{\"refused_before_io\":" << refused
                  << ",\"inactive_writer_accepted\":true}\n";
        return 0;
    }
    check(mode=="write","mode");
    const auto out=std::filesystem::path(argv[3]);
    at1_native_resources::Package package;
    std::ifstream bf(blob,std::ios::binary); std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(bf),{}};
    check(package.load(bytes,why),why.c_str());
    std::cout<<"{\"cpu_size\":"<<sizeof(Cpu)<<",\"pc_offset\":"<<offsetof(Cpu,pc)<<",\"name_sizes\":[";
    for(unsigned i=0;i<9;++i) std::cout<<(i?",":"")<<package.assets()[i].logical_name.size()+1;
    std::cout<<"],\"states\":[";
    for(unsigned count: {0u,2u,64u,65u}) {
        at1_native_resources::session().reset();
        if(count==65) { state::Reader legacy(nullptr,0); legacy.set_version(11); at1_native_resources::session().state(legacy); }
        g_cpu.pc=0x10243c;
        for(auto [p,v]: {std::pair{0x102298u,0x27bdfed0u},{0x100388u,0x27bdfff0u},{0x10243cu,0x0040882du},{0x1024d8u,0xdfb00110u}}) st32(p,v);
        for(unsigned i=0;i<count && count!=65;++i) {
            const auto &name=package.assets()[i%9].logical_name;
            const auto n=0x180000+i*128;
            std::memcpy(g_ram+n,name.c_str(),name.size()+1);
            g_cpu.r[4].w[0]=n; g_cpu.r[5].w[0]=0x190000+i*4;
            g_cpu.r[29].w[0]=0x1800000-i*0x10000; g_cpu.r[31].w[0]=0xface000;
            check(at1_native_resources::session().prepare(g_cpu)>0,"prepare pending");
        }
        st32(0x863dd0,0x900000); st32(0x900000+0xcd224,17);
        const auto actor=0x900000+0xdfee0;
        g_ram[actor+35817]=1; st32(actor+36,77); st32(actor+44,1234);
        const std::uint64_t decoy=7; std::memcpy(g_spr+kScratchpadSize-1596,&decoy,8);
        Capture w;
        const auto invalidations = window_invalidations;
        machine_state(w);
        check(window_invalidations == invalidations, "writer invalidated compiled window matches");
        const auto name="v"+std::to_string(kStateVersion)+"-"+std::to_string(count==65?0:count)+(count==65?"-inactive":"")+".state";
        write(out/name,w.out);
        std::cout<<(count?",":"")<<"{\"file\":\""<<name<<"\",\"cpu_offset\":"<<w.cpu<<",\"ram_offset\":"<<w.ram<<",\"frame_offset\":"<<w.frame<<",\"frame\":"<<g_frames<<",\"pc\":"<<g_cpu.pc<<",\"pending\":"<<(count==65?0:count)<<",\"active\":"<<(count!=65)<<"}";
        if(count==65) {
            // The preflight fixture stubs later GIF and HiP sections. The
            // three versions have the same inspected prefix and CLUT data.
            for(const std::uint32_t version:{13u,14u}) {
                auto earlier=w.out;std::memcpy(earlier.data()+8,&version,4);
                const auto name="v"+std::to_string(version)+".state";
                write(out/name,earlier);
                std::cout<<",{\"file\":\""<<name<<"\",\"cpu_offset\":"<<w.cpu<<",\"ram_offset\":"<<w.ram<<",\"frame_offset\":"<<w.frame<<",\"frame\":"<<g_frames<<",\"pc\":"<<g_cpu.pc<<",\"pending\":0,\"active\":0}";
            }
            // v12 lacks the comparators; v11 additionally lacks the resource prefix.
            const auto prefix=w.cpu-20;
            auto legacy=w.out;legacy.erase(legacy.end()-16,legacy.end()-8);
            const std::uint32_t v12=12;std::memcpy(legacy.data()+8,&v12,4);
            write(out/"v12.state",legacy);
            std::cout<<",{\"file\":\"v12.state\",\"cpu_offset\":"<<w.cpu<<",\"ram_offset\":"<<w.ram<<",\"frame_offset\":"<<w.frame<<",\"frame\":"<<g_frames<<",\"pc\":"<<g_cpu.pc<<",\"pending\":0,\"active\":0}";
            legacy.erase(legacy.begin()+12,legacy.begin()+12+prefix);
            const std::uint32_t version=11; std::memcpy(legacy.data()+8,&version,4);
            // Even a partial load that reaches the CPU but cannot restore RAM
            // must invalidate old window matches. A subsequent valid load does
            // so independently, and restores the production writer's state.
            state::Reader partial(legacy.data(), w.ram-prefix);
            bool truncated = false;
            try { machine_state(partial); }
            catch (const std::runtime_error &e) { truncated = std::string_view(e.what()) == "state file is truncated"; }
            check(truncated && window_invalidations == invalidations+1, "partial load kept old code window matches");
            g_frames=0; g_cpu.pc=0;
            state::Reader r(legacy.data(),legacy.size()); machine_state(r);
            check(window_invalidations == invalidations+2, "legacy load kept old code window matches");
            check(g_frames==0x100000002ull && g_cpu.pc==0x10243c,"legacy actual reader");
            write(out/"v11.state",legacy);
            std::cout<<",{\"file\":\"v11.state\",\"cpu_offset\":"<<w.cpu-prefix<<",\"ram_offset\":"<<w.ram-prefix<<",\"frame_offset\":"<<w.frame-prefix<<",\"frame\":"<<g_frames<<",\"pc\":"<<g_cpu.pc<<",\"pending\":0,\"active\":0}";
        }
    }
    std::cout<<"]}\n"; return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<"\n"; return 1; } }
