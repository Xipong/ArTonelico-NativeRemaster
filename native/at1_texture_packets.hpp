#pragma once
// Source-selected materials accompany their actual TEX0 writes. The material
// owns resource identities; its TEX0 value only authenticates that write.
#include "at1_hud_packets.hpp"
#include "at1_tim2_transfer.hpp"
#include <bit>
#include <stdexcept>

namespace at1::texture_packets {
inline constexpr unsigned bank_bytes=8192,capacity=256;
using Source=hud_packets::TextureSource;
struct Binding {
    std::uint32_t offset{},reserved{};
    Source source{};
};
struct Claims {
    std::uint32_t count{},reserved{};
    std::uint64_t epoch{};
    std::array<Binding,capacity> bindings{};
};
static_assert(std::is_trivially_copyable_v<Claims>);
inline bool valid(const Source &source) noexcept {
    using Id=ps2::at1_tim2_transfer::SourceIdentity;
    const auto id=[](const auto &s) {return Id{s.object,s.part,s.bank}.valid();};
    if(!source || (source.surface && (source.image || source.palette)) ||
       !id(source.image) || !id(source.palette.image) || source.image.part) return false;
    if(source.palette && (source.palette.image.part!=1 || source.palette.first>=512 ||
       (source.palette.count!=16 && source.palette.count!=256) ||
       source.palette.row>1023 || source.palette.column>1008 ||
       source.palette.order>ps2::scene_source::PaletteSource::Order::index8)) return false;
    return true;
}
inline bool valid(const Claims &claims,unsigned bytes) noexcept {
    if(claims.reserved || claims.count>capacity || (claims.count && !claims.epoch))return false;
    unsigned end=0;
    for(unsigned i=0;i<claims.count;++i) {
        const auto &b=claims.bindings[i];
        if(b.reserved || (b.offset&7u) || b.offset<end || bytes<8 || b.offset>bytes-8 || !valid(b.source))return false;
        end=b.offset+8;
    }
    return true;
}
namespace detail {
struct Pending {
    Source source;
    std::array<ps2::scratch_revision::LaneSnapshot,3> lanes;
};
// Only the EE author stages and seals. Fixed lane slots need neither a lock,
// allocation nor sorting on a draw. Other owners invalidate through an epoch.
inline std::atomic<std::uint64_t> epoch{1};
inline thread_local std::uint64_t current_epoch{};
inline thread_local std::array<Pending,2*bank_bytes/8> pending;
inline thread_local std::array<std::array<std::uint64_t,bank_bytes/512>,2> used{};
inline void current() noexcept {
    const auto now=epoch.load(std::memory_order_acquire);
    if(now!=current_epoch) {used={};current_epoch=now;}
}
template<class F> void each(unsigned bank,F &&f) {
    for(unsigned group=0;group<used[bank].size();++group)
        for(auto bits=used[bank][group];bits;bits&=bits-1)
            f(group*64+unsigned(std::countr_zero(bits)));
}
}
inline void reset() noexcept {detail::epoch.fetch_add(1,std::memory_order_release);}
inline bool has_staged(unsigned bank) noexcept {
    detail::current();
    return bank<2 && std::ranges::any_of(detail::used[bank],[](auto bits){return bits!=0;});
}
// The authenticated writer calls this after its TEX0 store. Rewriting either
// header lane or TEX0, even with identical bytes, retires this material claim.
inline bool stage(unsigned offset,const Source &source,unsigned tag_offset) noexcept {
    if(!valid(source) || (offset&7u) || (tag_offset&15u) || offset>=2*bank_bytes ||
       tag_offset>=offset || offset/bank_bytes!=tag_offset/bank_bytes || offset<tag_offset+16)return false;
    detail::current();
    detail::Pending value{source,{ps2::scratch_revision::snapshot64(tag_offset),
        ps2::scratch_revision::snapshot64(tag_offset+8),ps2::scratch_revision::snapshot64(offset)}};
    if(!std::ranges::all_of(value.lanes,ps2::scratch_revision::matches64))return false;
    detail::pending[offset/8]=value;
    const auto lane=(offset%bank_bytes)/8;
    detail::used[offset/bank_bytes][lane/64]|=std::uint64_t{1}<<(lane%64);
    return true;
}
inline bool overlaps_pending(unsigned offset,unsigned bytes) noexcept {
    if(offset>=2*bank_bytes || !bytes || bytes>bank_bytes-offset%bank_bytes)return false;
    detail::current();bool overlap=false;
    detail::each(offset/bank_bytes,[&](unsigned lane) {
        const auto at=offset/bank_bytes*bank_bytes+lane*8;
        if(at<offset+bytes && offset<at+8 &&
           std::ranges::all_of(detail::pending[at/8].lanes,ps2::scratch_revision::matches64))overlap=true;
    });
    return overlap;
}
inline void seal(unsigned offset,std::span<const std::uint8_t> bytes,Claims &out) {
    out={};
    if((offset!=0 && offset!=bank_bytes) || bytes.empty() || bytes.size()>bank_bytes)return;
    detail::current();
    const auto bank=offset/bank_bytes;
    detail::each(bank,[&](unsigned lane) {
        const auto at=lane*8;
        const auto &value=detail::pending[(offset+at)/8];
        if(at+8>bytes.size() || !std::ranges::all_of(value.lanes,ps2::scratch_revision::matches64))return;
        std::uint64_t tex0{};std::memcpy(&tex0,bytes.data()+at,8);
        if(tex0!=value.source.tex0)return;
        if(out.count==capacity)throw std::runtime_error("too many source materials in a display bank");
        out.bindings[out.count++]={at,0,value.source};
    });
    detail::used[bank]={};
    if(out.count)out.epoch=detail::current_epoch;
}
class Walker {
    const std::uint8_t *bytes_{};
    const Claims *claims_{};
    unsigned cursor_{};
public:
    Walker()=default;
    Walker(const std::uint8_t *bytes,const Claims &claims):bytes_(bytes),claims_(&claims) {}
    explicit operator bool() const noexcept {return claims_ && claims_->count;}
    const Source *at(const std::uint8_t *word,std::uint64_t tex0) {
        if(!claims_ || !bytes_ || word<bytes_)return nullptr;
        const auto offset=std::size_t(word-bytes_);
        while(cursor_<claims_->count && claims_->bindings[cursor_].offset<offset)++cursor_;
        if(cursor_==claims_->count || claims_->bindings[cursor_].offset!=offset)return nullptr;
        const auto &source=claims_->bindings[cursor_++].source;
        if(source.tex0!=tex0)throw std::logic_error("source material no longer matches its TEX0 write");
        return &source;
    }
};
}
