#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstdint>
#include <limits>
#include <utility>

namespace ps2::gs::gpu::hw::texture_import {
using Pages = std::bitset<512>;
inline constexpr unsigned clut_slots = 2048;
// Keep the oldest slot read by the preceding logical submit outside the next
// write window, leaving two slots for carry-over seeds.
inline constexpr unsigned clut_submit_capacity = (clut_slots - 3) / 2;

struct PaletteIdentity {
    std::uint64_t revision{};
    unsigned cbp{};
    bool canonical{};
    bool operator==(const PaletteIdentity &) const = default;
};

// Mark inclusive page coordinates in the 512-page physical address space.
inline void add_page_rows(Pages &out,unsigned bp,unsigned stride,unsigned left,unsigned right,
                          unsigned top,unsigned bottom) {
    // Unaligned bases touch one more physical page at the end of each row.
    const unsigned columns=right-left+1u+unsigned((bp&31u)!=0);
    const unsigned first=(bp/32+top*stride+left)&511u;
    if(top==bottom && left==right) {
        out.set(first);
        if(bp&31u) out.set((first+1)&511u);
        return;
    }
    if(stride<=columns || top==bottom) {
        const auto span=std::uint64_t(bottom-top)*stride+columns;
        if(span>=512) {out.set();return;}
        if(span>8) {
            // Contiguous page rows form a single circular interval in VRAM.
            auto bits=std::bitset<512>{}.set()>>(512-span);
            out|=(bits<<first)|(bits>>(512-first));
            return;
        }
    }
    for(unsigned row=top,base=first;row<=bottom;++row,base+=stride)
        for(unsigned x=0;x<columns;++x) out.set((base+x)&511u);
}

// Packed words address a 2048x2048 coordinate torus and then a 4 MiB
// physical torus. Each swizzle uses offsets in one 8 KiB logical page.
// Include the adjacent physical page if the base is not page-aligned.
inline void write_rectangle(Pages &out, unsigned bp, unsigned bw, unsigned pw, unsigned ph,
                            unsigned x, unsigned y, unsigned width, unsigned height) {
    if (!width || !height) return;
    const auto axis = [](unsigned first, unsigned count) {
        constexpr unsigned span = 2048;
        first %= span;
        if (count >= span) return std::array{0u, span, 0u, 0u};
        const auto end = first + count;
        return std::array{first, std::min(end, span), 0u, end > span ? end-span : 0};
    };
    const auto xs = axis(x,width), ys = axis(y,height);
    const auto pitch = std::max(1u,bw*64u/pw);
    for (auto j : {0,2}) for (auto i : {0,2}) {
        if (ys[j] == ys[j+1] || xs[i] == xs[i+1]) continue;
        add_page_rows(out,bp,pitch,xs[i]/pw,(xs[i+1]-1)/pw,ys[j]/ph,(ys[j+1]-1)/ph);
    }
}

// IMAGE uploads may begin and end halfway through a row; account for the
// leading/trailing fragment without marking the untouched middle of that row.
inline void write_upload(Pages &out, const std::uint32_t *rec, unsigned pw, unsigned ph) {
    const auto pitch = rec[5];
    auto count = rec[7];
    if (!pitch || !count) return;
    auto row = rec[6]/pitch;
    const auto column = rec[6]%pitch;
    const auto leading = std::min(count,pitch-column);
    write_rectangle(out,rec[0],rec[1],pw,ph,rec[3]+column,rec[4]+row,leading,1);
    count -= leading;
    ++row;
    const auto full = count/pitch;
    write_rectangle(out,rec[0],rec[1],pw,ph,rec[3],rec[4]+row,pitch,full);
    write_rectangle(out,rec[0],rec[1],pw,ph,rec[3],rec[4]+row+full,count%pitch,1);
}

template<class F, std::size_t... N>
void visit_page_blocks(const Pages &pages, F visit, std::index_sequence<N...>) {
    const auto group = [&]<std::size_t I>() {
        static const auto low = Pages(std::numeric_limits<std::uint64_t>::max());
        const auto bits=((pages >> (I*64)) & low).to_ullong();
        if(bits) visit(I,bits);
    };
    (group.template operator()<N>(), ...);
}

template<class F>
void visit_set_bits(std::uint64_t bits,F visit) {
    while(bits) {
        visit(unsigned(std::countr_zero(bits)));
        bits&=bits-1;
    }
}

// The ordered encoder owns these counters: record each mutation where it
// enters the GPU command tape, never at guest production or GPU completion.
class Versions {
    std::array<std::uint64_t, 512> packed_{};
    std::array<std::uint64_t, 8> block_latest_{};
    struct Latch {
        std::uint64_t serial{}, epoch{};
        PaletteIdentity source{};
    };
    std::array<Latch, clut_slots> latched_{};
    std::uint64_t serial_{};
    std::uint64_t epoch_{1};

    std::uint64_t next() {
        if (serial_ == std::numeric_limits<std::uint64_t>::max()) {
            clear();
            packed_.fill(0);
            block_latest_.fill(0);
            latched_.fill({});
            serial_ = 0;
        }
        return ++serial_;
    }
public:
    const std::uint64_t &epoch() const { return epoch_; }
    void clear() { if (!++epoch_) ++epoch_; }

    void write(const Pages &pages) {
        if (pages.none()) return;
        const auto seq = next();
        visit_page_blocks(pages,[&](unsigned block,std::uint64_t bits) {
            auto *first=packed_.data()+block*64;
            block_latest_[block]=seq;
            if(bits==~std::uint64_t{}) std::fill_n(first,64,seq);
            else visit_set_bits(bits,[&](unsigned p){first[p]=seq;});
        },std::make_index_sequence<8>{});
    }
    void latch(unsigned slot) { latched_[slot % clut_slots] = {next(),0,{}}; }

    // The production CSM1 CT32 8-bit kernel permutes entries in a 16x16
    // rectangle: swizzle blocks 0,1,2,3, each 256 bytes, at the actual CBP.
    // The upper 256 slot entries are inherited but the gated consumer reads
    // only the lower half. CSM2, partial and unknown writes are slot-local.
    void latch(const std::uint32_t *record) {
        const auto slot=record[1];
        if(slot>=clut_slots) return;
        latch(slot);
        const auto cbp=record[2];
        if(cbp>=0x4000u || record[3]!=0 || record[4]!=0 || record[6]!=1 || record[10]!=(256u<<16)) return;
        const auto revision=std::max(packed_[cbp>>5],packed_[((cbp+3u)&0x3fffu)>>5]);
        auto &entry=latched_[slot];
        entry.epoch=epoch_;
        entry.source={revision,cbp,true};
    }

    // Compare the frozen source as of the actual load, not the current CBP
    // contents. A subsequent write to VRAM cannot change an old latch.
    PaletteIdentity palette(unsigned slot,bool lower_ct32) const {
        if(slot>=clut_slots) return {};
        const auto &entry=latched_[slot];
        return lower_ct32 && entry.epoch==epoch_ ? entry.source : PaletteIdentity{entry.serial,0,false};
    }

    std::uint64_t revision(const Pages &pages, unsigned slot = clut_slots) const {
        auto latest = slot < clut_slots ? latched_[slot].serial : std::uint64_t{};
        visit_page_blocks(pages,[&](unsigned block,std::uint64_t bits) {
            if(block_latest_[block]<=latest) return;
            if(bits==~std::uint64_t{}) latest=block_latest_[block];
            else visit_set_bits(bits,[&](unsigned p){latest=std::max(latest,packed_[block*64+p]);});
        },std::make_index_sequence<8>{});
        return latest;
    }
};

inline Versions versions;
inline const std::uint64_t &epoch = versions.epoch();
// The production decoder is reset when the graphics device or memory changes.
inline void invalidate() { versions.clear(); }
}
