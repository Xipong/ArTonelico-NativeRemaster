// Production Package/Session checks with isolated RAM. The allocator completion
// is supplied by this fixture; this is not an AOT allocator, game or GPU run.
#include "at1_native_resources.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <type_traits>
#include <utility>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { throw std::runtime_error("unexpected watch"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected MMIO read"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("unexpected MMIO write"); }
}
using namespace ps2;
using namespace ps2::at1_native_resources;
template<class T> concept BorrowableResource = requires(T &&owner) {
    ResourceProviderView::bind(std::forward<T>(owner));
};
static_assert(BorrowableResource<Package &> && BorrowableResource<const Package &>);
static_assert(!BorrowableResource<Package> && !BorrowableResource<const Package>);
static_assert(!std::is_polymorphic_v<Package>);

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
        const auto provider=ResourceProviderView::bind(package);
        check(!provider.find("missing") && provider.payload(package.assets().size()).empty(),
              "provider miss/fallback contract changed");
        for (const auto &asset:package.assets()) {
            const auto *found=provider.find(asset.logical_name);
            check(found && found->ordinal==asset.ordinal && found->decoded_size==asset.decoded_size,
                  "provider lookup returned the wrong resource");
            check(std::ranges::equal(provider.payload(asset.ordinal),package.payload(asset.ordinal)) &&
                  provider.payload(asset.ordinal).size()==asset.decoded_size,
                  "provider borrowed payload differs from concrete package");
            const auto *named=package.find(asset.logical_name);
            check(named && named->ordinal==asset.ordinal,"logical index disagrees with ordinal");
            check(!package.find(asset.source_name),"raw LZR name intercepted as decoded TIM2");
            const auto payload=package.payload(asset.ordinal);
            check(payload.size()==asset.decoded_size &&
                  std::equal(payload.begin(),payload.end(),data.begin()+asset.offset),"decoded bytes changed");
        }
    }
}
constexpr std::uint32_t name_at=0x200000,out_at=0x200100,stack_at=0x1800000,dest_at=0x1000000,caller=0x102000;
Cpu request(std::string_view name,std::uint32_t stack=stack_at) {
    std::fill_n(g_ram+name_at,80,0);
    std::copy(name.begin(),name.end(),g_ram+name_at);st32(out_at,0xcafebabe);
    Cpu cpu{};cpu.pc=kResourceLoader.words[0].address;cpu.budget=20000000;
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
void session_cases(const std::filesystem::path &root,const PackageCase &test,bool directory=false) {
    const auto original=root/test.file;
    const auto file=directory ? std::filesystem::path(original.string()+".directory") : original;
    std::string error;
    Package package;check(package.load(read(original),error,test.binding),"session package load failed");
    Session session;check(session.configure(file,kElfSha256,error,test.binding),"session configure failed");
    for (const auto &word:kResourceLoader.words) st32(word.address,word.instruction);
    const auto &asset=package.assets().back();
    auto cpu=request(asset.logical_name);const auto before=cpu;
    check(session.prepare(cpu)==asset.decoded_size && session.pending_count()==1,"prepare failed for variable-count last asset");
    unchanged(before,cpu);
    rejected([&]{session.prepare(cpu);},"duplicate pending frame admitted");
    rejected([&]{session.configure(file,kElfSha256,error,test.binding);},"reconfigure abandoned pending allocator");
    state::Writer saved;session.state(saved);
    completion(cpu);const auto finish_before=cpu;
    check(session.finish(cpu) && !session.pending_count(),"allocator continuation was not handled exactly once");
    check(ld32(out_at)==asset.decoded_size &&
          std::memcmp(g_ram+dest_at,package.payload(asset.ordinal).data(),asset.decoded_size)==0,
          "completion did not preserve original payload/size");
    check(cpu.budget==finish_before.budget-std::int32_t((asset.decoded_size+15)/16) && cpu.pc==finish_before.pc,
          "completion changed PC or lost copy timing accounting");
    check(!session.finish(cpu),"completed frame was handled again");
    // Restored/exhausted CPU budgets must stay exhausted after native copying.
    // In particular, signed underflow must not wrap into a positive timeslice.
    for (const auto budget : {std::numeric_limits<std::int32_t>::min(),
                              std::numeric_limits<std::int32_t>::min()+1,
                              std::int32_t(-1), std::int32_t(0), std::int32_t(1)}) {
        cpu=request(asset.logical_name);
        check(session.prepare(cpu)==asset.decoded_size,"budget regression prepare failed");
        completion(cpu);cpu.budget=budget;
        const auto expected=std::max(std::int64_t(budget)-std::int64_t((asset.decoded_size+15)/16),
                                    std::int64_t(std::numeric_limits<std::int32_t>::min()));
        check(session.finish(cpu) && !session.pending_count(),"budget regression finish failed");
        check(cpu.budget==expected,"native resource copy budget underflowed");
    }

    Session restored;check(restored.configure(file,kElfSha256,error,test.binding),"restore configure failed");
    state::Reader reader(saved.out.data(),saved.out.size());restored.state(reader);
    cpu=request(asset.logical_name);completion(cpu);
    check(restored.finish(cpu) && !restored.pending_count(),"matching package pending state did not resume");
    auto malformed=saved.out;
    const std::uint32_t bad_ordinal=std::uint32_t(package.assets().size());
    // prepare fills the last free slot. Serialized layout remains state-v12.
    std::memcpy(malformed.data()+8+4+64+63*24+16,&bad_ordinal,4);
    state::Reader bad(malformed.data(),malformed.size());
    rejected([&]{restored.state(bad);},"state accepted an out-of-bounds package ordinal");
    check(!restored.pending_count(),"rejected state partially published pending frames");
    for (const auto &name:{asset.source_name,std::string("res/TIM/test/missing.tm2")}) {
        cpu=request(name);const auto fallback=cpu;
        check(session.prepare(cpu)==0 && !session.pending_count(),"unknown/compressed request did not fall through");
        unchanged(fallback,cpu);
    }
    cpu=request(asset.logical_name);cpu.r[5].w[0]=cpu.r[29].w[0]-4;
    check(session.prepare(cpu)==0,"output alias inside guarded stack admitted");
    cpu=request(asset.logical_name);cpu.r[4].w[0]=kRamSize-2;g_ram[kRamSize-2]='x';g_ram[kRamSize-1]='y';
    check(session.prepare(cpu)==0,"unterminated name crossed EE RAM boundary");
    const auto seam=kResourceLoader.words[0];st32(seam.address,seam.instruction^1);
    cpu=request(asset.logical_name);check(session.prepare(cpu)==0,"drifted loader instruction admitted");
    st32(seam.address,seam.instruction);
    cpu=request(asset.logical_name);check(session.prepare(cpu)>0,"failed to prepare fatal ABI case");
    completion(cpu);cpu.r[18].w[0]^=4;
    rejected([&]{session.finish(cpu);},"post-allocation ABI drift silently retried");
    check(session.pending_count()==1 && ld32(out_at)==0xcafebabe,"fatal completion changed output/pending ownership");
    session.reset();check(!session.pending_count() && session.ready(),"cold reset lost verified package");
    for (unsigned i=0;i<64;++i) {
        cpu=request(asset.logical_name,stack_at+i*kResourceLoader.stack_guard_bytes);
        check(session.prepare(cpu)==asset.decoded_size,"bounded pending capacity too small");
    }
    cpu=request(asset.logical_name,stack_at+64*kResourceLoader.stack_guard_bytes);
    check(session.prepare(cpu)==0 && session.pending_count()==64,"pending capacity overflow");
    session.reset();
    Session inactive;
    state::Writer disabled;inactive.state(disabled);
    state::Reader off(disabled.out.data(),disabled.out.size());session.state(off);
    check(!session.ready() && session.prepare(cpu)==0,"inactive state enabled native pending protocol");
    session.reset();check(session.ready(),"cold reset did not restore verified native package");
    check(!session.configure(file,"wrong-boot",error,test.binding) && !session.ready(),"wrong loaded ELF admitted");
    check(!session.configure(file.string()+".missing",kElfSha256,error,test.binding),"missing optional package admitted");
}
void directory_refusals(const std::filesystem::path &root) {
    const auto &test=cases[0];
    const auto folder=std::filesystem::path((root/test.file).string()+".directory");
    const auto index=read(folder/"index.at1res"), payload=read(folder/"00000000.bin");
    const auto write=[](const std::filesystem::path &path,const std::vector<std::uint8_t> &bytes) {
        std::ofstream f(path,std::ios::binary|std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        check(bool(f),"fixture directory write failed");
    };
    Session s;std::string error;
    const auto refused=[&] {
        check(!s.configure(folder,kElfSha256,error,test.binding) && !s.ready() && !error.empty(),
              "partial/corrupt directory accepted");
        auto cpu=request("res/TIM/test/asset-000.tm2");const auto before=cpu;
        check(s.prepare(cpu)==0 && !s.pending_count(),"directory failure lost original fallback");
        unchanged(before,cpu);
    };
    std::filesystem::remove(folder/"index.at1res");refused();write(folder/"index.at1res",index);
    std::filesystem::remove(folder/"00000000.bin");refused();write(folder/"00000000.bin",payload);
    auto short_payload=payload;short_payload.pop_back();write(folder/"00000000.bin",short_payload);refused();
    auto long_payload=payload;long_payload.push_back(0);write(folder/"00000000.bin",long_payload);refused();
    auto changed=payload;changed.back()^=1;write(folder/"00000000.bin",changed);refused();
    write(folder/"00000000.bin",payload);
    auto bad_index=index;bad_index[24]^=1;write(folder/"index.at1res",bad_index);refused();
    auto short_index=index;short_index.pop_back();write(folder/"index.at1res",short_index);refused();
    auto long_index=index;long_index.push_back(0);write(folder/"index.at1res",long_index);refused();
    write(folder/"index.at1res",index);
    std::filesystem::remove(folder/"00000000.bin");
    std::filesystem::create_symlink(root/test.file,folder/"00000000.bin");refused();
    std::filesystem::remove(folder/"00000000.bin");write(folder/"00000000.bin",payload);
    const auto alias=root/"directory-alias";
    std::filesystem::create_directory_symlink(folder,alias);
    check(!s.configure(alias,kElfSha256,error,test.binding),"directory symlink accepted");
    std::filesystem::remove(alias);
    check(s.configure(folder,kElfSha256,error,test.binding),"restored directory did not recover");
    // A changed, structurally valid package needs its NEW reviewed binding.
    for (const auto &edited:cases) if (std::string_view(edited.name)=="edited-rebound") {
        const auto edited_folder=std::filesystem::path((root/edited.file).string()+".directory");
        check(!s.configure(edited_folder,kElfSha256,error,cases[1].binding),"edited payload accepted under old binding");
        check(s.configure(edited_folder,kElfSha256,error,edited.binding),"edited payload rejected under updated binding");
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"usage: MODE CASE_ROOT");
        const std::string mode=argv[1];const std::filesystem::path root=argv[2];
        if (mode=="packages") package_cases(root);
        else if (mode=="directories") {
            for (const auto &test:cases) if (test.accepted) session_cases(root,test,true);
            directory_refusals(root);
        }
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

