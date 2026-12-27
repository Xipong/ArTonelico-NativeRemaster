#pragma once

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "iop/kernel.hpp"
#include <map>
#include <optional>

namespace ps2::at1_movie_file {
disc::NativeFile source_file(std::uint32_t slot, const std::string &name, std::uint32_t first_sector);
}

namespace ps2::at1_movie_read_source {

// The CRI worker and the CDVDFSV RPC handler run on the same emulation
// thread. The worker identifies the request before sceCdRead submits N01.
struct Binding {
    std::uint32_t slot{}, request{}, file_sector{}, lsn{}, sectors{}, destination{}, issued{};
    std::string name;
    disc::NativeFile source;
    bool canceled{};
};
struct Grant {
    std::uint32_t slot{}, lsn{}, sectors{}, destination{};
};
// The retail allocator owns one CRI descriptor. Retired IOP commands keep
// their grant tokens below, but never a second live descriptor borrower.
inline std::optional<Binding> binding;
inline std::map<std::uint32_t,Grant> grants;     // IOP job.d -> command, including canceled commands
inline std::uint32_t selected{}, next_token{};

inline std::uint32_t guest_word(std::uint32_t address) {
    std::uint32_t value;
    std::memcpy(&value,ram_access_range(address,sizeof value),sizeof value);
    return value;
}

inline void cancel(std::uint32_t slot) {
    // Stop first drains the guest worker. It can still launch its N01 during
    // that drain. Keep the descriptor so even a late launch is tagged.
    if(binding && binding->slot==slot)binding->canceled=true;
}

inline void discard(std::uint32_t slot) {
    if (binding && binding->slot==slot) {
        selected=0;
        binding.reset();
    }
    for (auto &[token,grant]:grants) if(grant.slot==slot)grant.slot=0;
}

inline bool valid(const Binding &b) {
    constexpr std::uint32_t base=0x8e9150, stride=72, slots=40;
    return b.slot>=base && b.slot<base+stride*slots && (b.slot-base)%stride==0 &&
        // The lock-protected CRI allocator at 0x3B16E8 leases this one node.
        b.request==0x008e8418 && guest_word(b.slot+28)==b.request &&
        (b.canceled || (guest_word(b.request+8)==b.lsn && guest_word(b.request+12)==b.sectors &&
                        ram_address::offset(guest_word(b.request+16))==b.destination)) &&
        b.source.read && disc::native_read_current(b.source.mount) &&
        b.file_sector==disc::native_movie_sector(b.name) && b.lsn>=b.file_sector &&
        std::uint64_t(b.lsn-b.file_sector)+b.sectors<=b.source.size/disc::kSector &&
        b.issued<=b.sectors && b.destination<kRamSize &&
        std::uint64_t(b.sectors)*disc::kSector<=kRamSize-b.destination;
}
inline void bind(std::uint32_t slot,std::uint32_t request,std::string name,disc::NativeFile source,
                 std::uint32_t file_sector,std::uint32_t lsn,std::uint32_t sectors,std::uint32_t destination) {
    Binding b{slot,request,file_sector,lsn,sectors,ram_address::offset(destination),0,std::move(name),std::move(source)};
    if(!valid(b))throw std::runtime_error("invalid named movie CRI request");
    discard(slot);
    if(binding)throw std::runtime_error("CRI request already has a borrower");
    binding=std::move(b);
}

inline void select_request(std::uint32_t request) {
    selected=binding && binding->request==request ? request : 0;
}
inline void reset() { binding.reset(); grants.clear(); selected=next_token=0; }
inline bool busy() { return binding.has_value() || !grants.empty(); }

inline std::uint32_t claim(std::uint32_t lsn,std::uint32_t sectors,std::uint32_t destination) {
    if(!selected || !binding || binding->request!=selected)return 0;
    auto &b=*binding;
    destination=ram_address::offset(destination);
    if(lsn!=b.lsn+b.issued || destination!=b.destination+b.issued*disc::kSector ||
       sectors>b.sectors-b.issued || (!sectors && b.sectors))
        throw std::runtime_error("selected CRI request differs from its CDVDFSV command");
    if(guest_word(b.slot+28)!=b.request)throw std::runtime_error("movie CRI command lost its borrower");
    do { ++next_token; } while(!next_token || grants.contains(next_token));
    grants.emplace(next_token,Grant{b.slot,lsn,sectors,destination});
    b.issued+=sectors;
    selected=0;
    return next_token;
}

// Revalidate the grant on every dispatch without allocating a new file
// closure while an existing read is still in flight.
inline const Binding *owner(std::uint32_t token,std::uint32_t lsn,std::uint32_t sectors,std::uint32_t destination) {
    const auto grant=grants.find(token);
    if(grant==grants.end() || grant->second.lsn!=lsn || grant->second.sectors!=sectors ||
       grant->second.destination!=ram_address::offset(destination))
        throw std::runtime_error("unknown named movie CDVDFSV command");
    if(!binding || binding->slot!=grant->second.slot || !disc::native_read_current(binding->source.mount))return {};
    const auto &b=*binding;
    if(b.canceled || guest_word(b.slot+28)!=b.request)return {};
    return &b;
}

inline disc::NativeRead source(const Binding &b,std::uint32_t lsn,std::uint32_t sectors) {
    const auto bytes=std::size_t{sectors}*disc::kSector;
    const auto offset=std::uint64_t{lsn-b.file_sector}*disc::kSector;
    return {b.source.mount,[file=b.source,offset,bytes](void *out) { if(bytes)file.read(offset,out,bytes); }};
}

inline bool canceled(std::uint32_t token) {
    const auto slot=grants.at(token).slot;
    return !binding || binding->slot!=slot || binding->canceled;
}

inline void finish(std::uint32_t token) {
    const auto it=grants.find(token);
    if(it==grants.end())throw std::runtime_error("unknown movie read completion");
    const auto slot=it->second.slot;
    grants.erase(it);
    if(binding && binding->slot==slot && binding->issued==binding->sectors &&
       std::none_of(grants.begin(),grants.end(),[slot](const auto &g){return g.second.slot==slot;}))
        binding.reset();
}

inline void state(ps2::state::Stream &s) {
    if(s.loading())reset();
    s.tag("sfd-jobs");
    s.pod(selected);
    s.pod(next_token);
    const auto nb=s.count(binding.has_value(),1);
    if(nb) {
        Binding incoming;
        auto &b=s.loading() ? incoming : *binding;
        s.pod(b.slot);s.pod(b.request);s.pod(b.file_sector);s.pod(b.lsn);s.pod(b.sectors);
        s.pod(b.destination);s.pod(b.issued);s.str(b.name,511);s.pod(b.canceled);
        if(s.loading())b.source=at1_movie_file::source_file(b.slot,b.name,b.file_sector);
        if(!valid(b))throw std::runtime_error("invalid movie request checkpoint");
        if(s.loading())binding=std::move(incoming);
    }
    if(selected && (!binding || binding->request!=selected))
        throw std::runtime_error("invalid selected movie request");
    const auto jobs=iop::kernel::scheduled_movie_reads();
    const auto ng=s.count(grants.size());
    if(ng!=jobs.size())throw std::runtime_error("movie checkpoint command count disagrees with IOP");
    auto command=[&](std::uint32_t &token,Grant &g) {
        s.pod(token);s.pod(g.slot);s.pod(g.lsn);s.pod(g.sectors);s.pod(g.destination);
        if(!token || g.destination>=kRamSize || std::uint64_t(g.sectors)*disc::kSector>kRamSize-g.destination)
            throw std::runtime_error("invalid movie command checkpoint");
        if(!g.slot)return;
        if(!binding || binding->slot!=g.slot)throw std::runtime_error("unknown movie command borrower");
        const auto &b=*binding;
        if(g.lsn<b.lsn || std::uint64_t(g.lsn-b.lsn)+g.sectors>b.issued ||
           g.destination!=b.destination+std::uint64_t(g.lsn-b.lsn)*disc::kSector)
            throw std::runtime_error("invalid movie command range");
    };
    if(s.saving())for(auto &[key,g]:grants) {auto token=key;command(token,g);}
    else {
        for(unsigned i=0;i<ng;++i) {
            std::uint32_t token{};Grant g;command(token,g);
            if(!grants.emplace(token,g).second)throw std::runtime_error("duplicate movie command");
        }
    }
    auto remaining=grants;
    for(const auto &job:jobs) {
        const auto found=remaining.find(job.d);
        if(found==remaining.end() || found->second.lsn!=job.a || found->second.sectors!=job.b ||
           found->second.destination!=ram_address::offset(job.c))
            throw std::runtime_error("movie checkpoint command disagrees with IOP");
        remaining.erase(found);
    }
}

}
