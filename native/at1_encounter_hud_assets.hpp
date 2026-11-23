#pragma once

#include "at1_authored_hud.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_installed_rpk.hpp"
#include "at1_model_sha256.hpp"

namespace at1::encounter_hud_assets {
namespace hud = authored_hud;
using model_resource::detail::sha256;
using model_resource::detail::Hash;

inline constexpr unsigned bank = 24;
// Retail image table row 0x40f284 resolves to res/TIM/map/AT_ENCOUNT.tm2.
// Its installed RPK/FP member (root 2504, member 3) is a named original,
// unrelated to the addresses selected by the old texture allocator.
inline constexpr std::string_view name="res/TIM/map/AT_ENCOUNT.tm2.lzr";
inline constexpr std::uint64_t rpk_offset=0x4d50a800;
inline constexpr unsigned member_bytes=7501, tim2_bytes=33856;
inline constexpr Hash compressed_sha{
    0x64,0x25,0x6f,0xbd,0xc0,0x95,0xd5,0xfa,0x3e,0x2a,0x98,0x69,0xdc,0x75,0xe8,0xe9,
    0x5a,0xb4,0x09,0x5c,0x4d,0x3b,0x41,0x64,0xb4,0x36,0x4d,0xf5,0x48,0xc8,0xa0,0x8e};
inline constexpr Hash decoded_sha{
    0xfa,0x30,0xf4,0xac,0x63,0x5f,0xad,0x53,0x15,0x9f,0x4b,0x2b,0xb2,0xf6,0x1c,0xa4,
    0x38,0x2b,0x5f,0xe9,0x8a,0x61,0xdd,0xba,0x3a,0x62,0x61,0xb3,0x5d,0x04,0xd3,0x5b};

class Atlas {
public:
    // Cold boot/installed asset owner. The bounded byte copy never exchanges
    // guest allocator state and works through either installed RPK layout.
    static Atlas load(ps2::at1::data::Layout &layout) noexcept {
        try {
            if (!layout.matches_retail_index()) return {};
            std::array<std::uint8_t,member_bytes> member{};
            const auto at=ps2::at1::installed_rpk::component_offset+rpk_offset;
            if (layout.read(at,member.data(),member.size())!=member.size()) return {};
            return from_member(member);
        } catch (...) { return {}; }
    }

    static Atlas from_member(hud::Bytes bytes) noexcept {
        try {
            if (bytes.size()!=member_bytes || sha256(bytes)!=compressed_sha) return {};
            // This private decoder is only called on the pinned installed
            // member. No EE execution, guest pointers, or mutable GS state.
            const auto bits=hud::le32(bytes,4), payload_bytes=hud::le32(bytes,8);
            if (hud::le32(bytes,0)!=0x00525a4cu || (bits&1) || bits>member_bytes*8 ||
                hud::le32(bytes,12)!=tim2_bytes || 16+(bits+7)/8+payload_bytes!=bytes.size()) return {};
            std::vector<std::uint8_t> decoded;
            decoded.reserve(tim2_bytes);
            std::size_t at=16+(bits+7)/8;
            for (unsigned i=0;i<bits/2;++i) {
                const unsigned mode=(bytes[16+i/4]>>(6-2*(i%4)))&3;
                if (at>=bytes.size()) return {};
                const auto a=bytes[at++];
                if (!mode) {
                    if (decoded.size()==tim2_bytes) return {};
                    decoded.push_back(a);
                } else if (mode==1) {
                    if (a>bytes.size()-at || a>tim2_bytes-decoded.size()) return {};
                    decoded.insert(decoded.end(),bytes.begin()+at,bytes.begin()+at+a);at+=a;
                } else {
                    if (at>=bytes.size()) return {};
                    const auto b=bytes[at++];
                    const unsigned n=mode==2?a:(b&15u);
                    if (n>tim2_bytes-decoded.size()) return {};
                    if (mode==2) decoded.insert(decoded.end(),n,b);
                    else {
                        const unsigned distance=(unsigned(a)<<4)|(b>>4);
                        if (!distance || distance>decoded.size()) return {};
                        for (unsigned k=0;k<n;++k) decoded.push_back(decoded[decoded.size()-distance]);
                    }
                }
            }
            if (at!=bytes.size()) return {};
            return from_tim2(decoded);
        } catch (...) { return {}; }
    }

    // Same admitted asset if the resource owner already owns decoded bytes.
    static Atlas from_tim2(hud::Bytes bytes) noexcept {
        try {
            Atlas result;
            if (bytes.size()==tim2_bytes && sha256(bytes)==decoded_sha) result.image_=hud::decode_tim2(bank,bytes);
            return result;
        } catch (...) { return {}; }
    }

    const hud::Image &image() const noexcept {return image_;}
private:
    hud::Image image_;
};
} // namespace at1::encounter_hud_assets
