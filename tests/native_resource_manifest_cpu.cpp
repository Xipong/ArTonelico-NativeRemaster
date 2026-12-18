// Production Package/Session checks with isolated RAM. The allocator completion
// is supplied by this fixture; this is not an AOT allocator, game or GPU run.
#include "fixtures/ram_probe.hpp"
#include "at1_native_resources.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <type_traits>
#include <utility>

#include "fixtures/ee_ram_only.hpp"
using namespace ps2;
using namespace ps2::at1_native_resources;
struct PackageCase { const char *name; const char *file; PackageBinding binding; bool accepted; };
#include "resource_manifest_cases.hpp"
namespace {
unsigned checks=0;
void check(bool value,const char *message) { ++checks; if (!value) throw std::runtime_error(message); }
template<class F> void rejected(F action,const char *message) {
    bool caught=false;
    try { action(); } catch (const std::runtime_error &) { caught=true; }
    check(caught,message);
}
std::vector<std::uint8_t> read(const std::filesystem::path &path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    check(bool(input),"fixture input missing");
    const auto size=input.tellg();
    check(size>=0 && std::uint64_t(size)<=kMaximumResourceBytes,"fixture input bound");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));input.seekg(0);
    check(bool(input.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short fixture input");
    return bytes;
}
void package_cases(const std::filesystem::path &root) {
    std::string error;
    const auto good=read(root/cases[0].file);
    for (const auto &test:cases) {
        Package package;
        check(package.load(good,error,cases[0].binding),"could not initialize package before reconfiguration");
        const auto data=read(root/test.file);
        const bool accepted=package.load(data,error,test.binding);
        if (accepted!=test.accepted) {
            std::cerr<<"package case="<<test.name<<" error="<<error<<'\n';
            throw std::runtime_error("wrong package admission");
        }
        check(accepted==package.ready(),"failed package retained ready flag");
        if (!accepted) {
            check(!error.empty() && package.assets().empty() && package.payload(0).empty() &&
                  package.digest().empty() && !package.find("res/TIM/test/asset-000.tm2"),
                  "failed package retained data/index/digest");
            continue;
        }
        check(error.empty() && package.assets().size()==test.binding.asset_count &&
              package.digest()==test.binding.blob_sha256,"accepted package has wrong manifest");
        check(package.payload(package.assets().size()).empty(),"out-of-bounds ordinal admitted");
        check(!package.find("missing"),"unknown name unexpectedly resolved");
        std::size_t expected_offset=128+224*test.binding.asset_count;
        for (const auto &asset:package.assets()) {
            const auto *named=package.find(asset.logical_name());
            check(named && named->package_ordinal==asset.package_ordinal,"logical index disagrees with ordinal");
            check(!package.find(asset.original_name),"raw LZR name intercepted as decoded TIM2");
            const auto payload=package.payload(asset.package_ordinal);
            check(payload.size()==asset.tim2.size() &&
                  std::equal(payload.begin(),payload.end(),data.begin()+expected_offset),"decoded bytes changed");
            expected_offset+=payload.size();
        }
    }
}
constexpr std::uint32_t name_at=0x200000,out_at=0x200100,stack_at=0x1800000,dest_at=0x1000000,caller=0x102000;
Cpu request(std::string_view name,std::uint32_t stack=stack_at) {
    std::fill_n(g_ram+name_at,80,0);
    std::copy(name.begin(),name.end(),g_ram+name_at);st32(out_at,0xcafebabe);
    Cpu cpu{};cpu.pc=0x102298u;cpu.budget=20000000;
    cpu.r[4].w[0]=name_at;cpu.r[5].w[0]=out_at;cpu.r[29].w[0]=stack;cpu.r[31].w[0]=caller;
    return cpu;
}
void completion(Cpu &cpu) {
    cpu.r[29].w[0]-=kResourceLoader.frame_bytes;
    cpu.r[17].w[0]=name_at;cpu.r[18].w[0]=out_at;cpu.r[2].w[0]=dest_at;
    st32(cpu.r[29].w[0]+kResourceLoader.saved_caller_offset,caller);
}
void unchanged(const Cpu &before,const Cpu &after) {
    check(std::memcmp(&before,&after,sizeof before)==0 && ld32(out_at)==0xcafebabe,
          "prepare/fallback changed guest CPU or output");
}
void session_cases(const std::filesystem::path &root,const PackageCase &test) {
    const auto file=root/test.file;
    std::string error;
    Package package;check(package.load(read(file),error,test.binding),"session package load failed");
    Session session;check(session.configure(file,kElfSha256,error,test.binding),"session configure failed");
    const auto &asset=package.assets().back();
    Cpu unknown{};
    check(!session.finish(unknown),"zero SP matched an empty allocator slot");
    auto cpu=request(asset.logical_name());const auto before=cpu;
    constexpr unsigned unrelated_pixels=0x1d00000;
    bool observed_pixels=false;
    publish_ram_probe(unrelated_pixels,1,[&](std::uint8_t *pixel){observed_pixels=true;*pixel=83;});
    check(session.prepare(cpu)==asset.tim2.size() && session.pending_count()==1,"prepare failed for variable-count last asset");
    check(!observed_pixels && deferred_ram::pending.load(),"asset name lookup waited for unrelated pixels");
    check(*ram_access_range(unrelated_pixels,1)==83 && observed_pixels,"real pixel observation lost its write");
    unchanged(before,cpu);
    rejected([&]{session.prepare(cpu);},"duplicate pending frame admitted");
    rejected([&]{session.configure(file,kElfSha256,error,test.binding);},"reconfigure abandoned pending allocator");
    state::Writer saved;session.state(saved);
    completion(cpu);const auto finish_before=cpu;
    check(session.finish(cpu) && !session.pending_count(),"allocator continuation was not handled exactly once");
    check(ld32(out_at)==asset.tim2.size() &&
          std::memcmp(g_ram+dest_at,package.payload(asset.package_ordinal).data(),asset.tim2.size())==0,
          "completion did not preserve original payload/size");
    check(cpu.budget==finish_before.budget-std::int32_t((asset.tim2.size()+15)/16) && cpu.pc==finish_before.pc,
          "completion changed PC or lost copy timing accounting");
    check(!session.finish(cpu),"completed frame was handled again");
    // Restored/exhausted CPU budgets must stay exhausted after native copying.
    // In particular, signed underflow must not wrap into a positive timeslice.
    for (const auto budget : {std::numeric_limits<std::int32_t>::min(),
                              std::numeric_limits<std::int32_t>::min()+1,
                              std::int32_t(-1), std::int32_t(0), std::int32_t(1)}) {
        cpu=request(asset.logical_name());
        check(session.prepare(cpu)==asset.tim2.size(),"budget regression prepare failed");
        completion(cpu);cpu.budget=budget;
        const auto expected=std::max(std::int64_t(budget)-std::int64_t((asset.tim2.size()+15)/16),
                                    std::int64_t(std::numeric_limits<std::int32_t>::min()));
        check(session.finish(cpu) && !session.pending_count(),"budget regression finish failed");
        check(cpu.budget==expected,"native resource copy budget underflowed");
    }

    Session restored;check(restored.configure(file,kElfSha256,error,test.binding),"restore configure failed");
    state::Reader reader(saved.out.data(),saved.out.size());restored.state(reader);
    cpu=request(asset.logical_name());completion(cpu);
    check(restored.finish(cpu) && !restored.pending_count(),"matching package pending state did not resume");
    auto malformed=saved.out;
    const std::uint32_t bad_ordinal=std::uint32_t(package.assets().size());
    // prepare fills the last free slot. Serialized layout remains state-v12.
    std::memcpy(malformed.data()+8+4+64+63*24+16,&bad_ordinal,4);
    state::Reader bad(malformed.data(),malformed.size());
    rejected([&]{restored.state(bad);},"state accepted an out-of-bounds package ordinal");
    check(!restored.pending_count(),"rejected state partially published pending frames");
    for (const auto &name:{asset.original_name,std::string("res/TIM/test/missing.tm2")}) {
        cpu=request(name);const auto fallback=cpu;
        check(session.prepare(cpu)==0 && !session.pending_count(),"unknown/compressed request did not fall through");
        unchanged(fallback,cpu);
    }
    cpu=request(asset.logical_name());cpu.r[5].w[0]=cpu.r[29].w[0]-4;
    check(session.prepare(cpu)==0,"output alias inside guarded stack admitted");
    cpu=request(asset.logical_name());cpu.r[4].w[0]=kRamSize-2;g_ram[kRamSize-2]='x';g_ram[kRamSize-1]='y';
    check(session.prepare(cpu)==0,"unterminated name crossed EE RAM boundary");
    cpu=request(asset.logical_name());check(session.prepare(cpu)>0,"failed to prepare fatal ABI case");
    completion(cpu);cpu.r[18].w[0]^=4;
    rejected([&]{session.finish(cpu);},"post-allocation ABI drift silently retried");
    check(session.pending_count()==1 && ld32(out_at)==0xcafebabe,"fatal completion changed output/pending ownership");
    session.reset();check(!session.pending_count() && session.ready(),"cold reset lost verified package");
    for (unsigned i=0;i<64;++i) {
        cpu=request(asset.logical_name(),stack_at+i*kResourceLoader.stack_guard_bytes);
        check(session.prepare(cpu)==asset.tim2.size(),"bounded pending capacity too small");
    }
    cpu=request(asset.logical_name(),stack_at+64*kResourceLoader.stack_guard_bytes);
    check(session.prepare(cpu)==0 && session.pending_count()==64,"pending capacity overflow");
    const auto resume=[&](unsigned i) {
        auto call=request(asset.logical_name(),stack_at+i*kResourceLoader.stack_guard_bytes);
        completion(call);
        check(session.finish(call) && !session.finish(call),"out-of-order completion lost its frame");
    };
    for(unsigned i=1;i<64;i+=2)resume(i);
    state::Writer sparse;session.state(sparse);
    session.reset();
    state::Reader preview(sparse.out.data(),sparse.out.size());session.state(preview,false);
    check(!session.pending_count(),"preflight activated a sparse continuation");
    state::Reader reload(sparse.out.data(),sparse.out.size());session.state(reload);
    check(session.pending_count()==32,"restore lost pending allocator frames");
    for(unsigned i=1;i<64;i+=2) {
        cpu=request(asset.logical_name(),stack_at+i*kResourceLoader.stack_guard_bytes);
        check(session.prepare(cpu)==asset.tim2.size(),"could not reuse sparse allocator slot");
    }
    for(unsigned i=64;i--;)resume(i);
    check(!session.pending_count(),"restored allocator retained completed frames");
    session.reset();
    Session inactive;
    state::Writer disabled;inactive.state(disabled);
    state::Reader off(disabled.out.data(),disabled.out.size());session.state(off);
    check(!session.ready() && session.prepare(cpu)==0,"inactive state enabled native pending protocol");
    session.reset();check(session.ready(),"cold reset did not restore verified native package");
    check(!session.configure(file,"wrong-boot",error,test.binding) && !session.ready(),"wrong loaded ELF admitted");
    check(!session.configure(file.string()+".missing",kElfSha256,error,test.binding),"missing optional package admitted");
}
}
// Use the synthetic 12-entry fixture. Keep file admission out of the timer.
void benchmark(const std::filesystem::path &root,const PackageCase &test) {
    std::string error;
    Session session;
    check(session.configure(root/test.file,kElfSha256,error,test.binding),"benchmark package admission");
    constexpr unsigned runs=250000;
    for(bool hit:{false,true}) {
        auto cpu=request(hit ? "res/TIM/test/asset-011.tm2" : "res/TIM/test/missing.tm2");
        auto completed=cpu;
        completion(completed);
        std::uint64_t total=0;
        const auto start=std::clock();
        for(unsigned i=0;i<runs;++i) {
            const auto bytes=session.prepare(cpu);
            total+=bytes;
            if(bytes)check(session.finish(completed),"benchmark orphaned allocation");
        }
        const auto elapsed=std::clock()-start;
        check(total==(hit ? runs*68u : 0u) && !session.pending_count(),"benchmark result changed");
        std::cout<<"hit="<<hit<<" ns/request="<<elapsed*1e9/CLOCKS_PER_SEC/runs<<" bytes="<<total<<'\n';
    }
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"usage: MODE CASE_ROOT");
        const std::string mode=argv[1];const std::filesystem::path root=argv[2];
        if (mode=="benchmark") {
            for(const auto &test:cases)if(std::string_view(test.name)=="many")benchmark(root,test);
        } else if (mode=="packages") package_cases(root);
        else if (mode=="sessions") {
            for (const auto &test:cases) if (test.accepted) session_cases(root,test);
            std::string error;
            Session first,second;
            check(first.configure(root/cases[0].file,kElfSha256,error,cases[0].binding),"first package configure");
            check(second.configure(root/cases[1].file,kElfSha256,error,cases[1].binding),"second package configure");
            state::Writer saved;first.state(saved);
            state::Reader reader(saved.out.data(),saved.out.size());
            rejected([&]{second.state(reader);},"state accepted different package content identity");
        } else throw std::runtime_error("unknown resource test mode");
        std::cout<<"NATIVE_RESOURCE_MANIFEST PASS mode="<<mode<<" checks="<<checks
                 <<" game=NOT_RUN allocator=AOT_NOT_EXECUTED gpu=NOT_RUN\n";
        return 0;
    } catch (const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; }
}

