#pragma once
#include "at1_model_sha256.hpp"
#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

// A native-only visibility receipt for the authenticated retail VU1 renderer.
// Original registers, clip flags, micro memory and GIF bytes are never changed.
namespace at1::vu_visibility {
inline constexpr std::uint32_t kMaxQwc=1024;
inline constexpr std::uint32_t kProgramBytes=1936;
inline constexpr model_resource::detail::Hash kProgramSha={
    0x8a,0x59,0xf2,0x53,0x81,0x01,0xad,0x7b,0x8b,0x1c,0x2f,0x19,0x90,0xe7,0x32,0x85,
    0xa5,0x39,0xbc,0x1a,0x82,0x85,0x0b,0xc2,0x2c,0x67,0x54,0x42,0x41,0x86,0x46,0x3e};
inline bool known_code(std::span<const std::uint8_t> code) {
    return code.size()>=kProgramBytes && model_resource::detail::sha256(code.first(kProgramBytes))==kProgramSha;
}
struct Message {
    std::uint64_t serial{},epoch{};
    std::uint32_t qwc{},reserved{};
    std::array<std::uint8_t,16*kMaxQwc> stream{};
    std::array<std::uint8_t,kMaxQwc> allow_native{};
};
static_assert(std::is_trivially_copyable_v<Message>);
inline std::uint32_t word(const std::uint8_t*p) noexcept { std::uint32_t v;std::memcpy(&v,p,4);return v; }
inline std::uint64_t dword(const std::uint8_t*p) noexcept { std::uint64_t v;std::memcpy(&v,p,8);return v; }

// Validate complete EOP framing and bind each bit to an actual PACKED XYZ
// with source ADC set. No byte-pattern search or inferred register ordering.
inline bool valid_message(const Message&m) noexcept {
    if(!m.serial || !m.epoch || !m.qwc || m.qwc>kMaxQwc || m.reserved)return false;
    bool any=false,ended=false;
    for(std::uint32_t i=0;i<kMaxQwc;++i)
        if(m.allow_native[i]>1 || (i>=m.qwc && m.allow_native[i]))return false;
    std::uint32_t pos=0;
    while(pos<m.qwc) {
        const auto tag=dword(m.stream.data()+16*pos),regs=dword(m.stream.data()+16*pos+8);
        if(m.allow_native[pos++])return false;
        const auto loops=std::uint32_t(tag&32767),flg=std::uint32_t((tag>>58)&3);
        auto nreg=std::uint32_t(tag>>60);if(!nreg)nreg=16;
        const auto body=flg==0?loops*nreg:flg==1?(loops*nreg+1)/2:loops;
        if(body>m.qwc-pos)return false;
        for(std::uint32_t i=0;i<body;++i)if(m.allow_native[pos+i]) {
            const auto reg=std::uint32_t((regs>>(4*(i%nreg)))&15);
            if(flg || (reg!=4 && reg!=5) || !(word(m.stream.data()+16*(pos+i)+12)&32768))return false;
            any=true;
        }
        pos+=body;
        if(tag&32768) { ended=true;break; }
    }
    return any && ended && pos==m.qwc;
}

// Owned by the VU1 execution thread (or its synchronous owner), never by EE UI
// state. The final native target still decides whether the frame is widescreen.
class Sender {
public:
    void reset() noexcept {
        finish();
        if(epoch_!=UINT64_MAX)++epoch_;else exhausted_=true;
    }
    void begin(bool authenticated,std::uint32_t entry) noexcept {
        finish();
        active_=authenticated && !exhausted_ && (entry==0x220 || entry==0x780);
        seen_.fill(false);
    }
    void finish() noexcept { active_=pending_=false;count_=clips_=0;native_clip_=0; }
    bool active() const noexcept { return active_; }
    // Before EVERY SQ/ISW in the authenticated program. A later write retires
    // a recorded qword even if it happens to restore exactly the same bytes.
    void write(std::uint32_t address) noexcept {
        if(active_ && (address>=16*kMaxQwc || (address&15) || seen_[address/16]))finish();
    }
    void clip(const ps2::Vu0Regs&r) noexcept {
        if(!active_)return;
        if(pending_ || clips_==kMaxQwc) { finish();return; }
        const auto &s=r.vf[19];const auto w=r.vf[7].w[3];
        // Unusual source float values keep their original visibility.
        const auto sx=r.vf[8].w[0];
        if(r.vf[7].w[0]!=0x45000000u || (w&0x80000000u) || !(w&0x7f800000u) || (w&0x7f800000u)==0x7f800000u ||
           !(sx&0x7f800000u) || (sx&0x7f800000u)==0x7f800000u) { finish();return; }
        // Prove the source half-width is the scene's 320 pixels. The same
        // microcode can also receive a custom subview or a GS guardband; those
        // clipping decisions must retain their original behavior.
        if(ps2::fp::mul(sx&ps2::fp::kAbs,0x43a00000u)!=w) { finish();return; }
        std::uint32_t flags=0,original=0;
        const auto limit=ps2::fp::key(w&ps2::fp::kAbs);
        for(unsigned i=0;i<3;++i) {
            if((s.w[i]&0x7f800000u)==0x7f800000u || (!(s.w[i]&0x7f800000u) && (s.w[i]&0x7fffffu))) { finish();return; }
            const auto source=ps2::fp::key(s.w[i]);
            const auto native=ps2::fp::key(i==0?ps2::fp::mul(s.w[i],0x3f400000u):s.w[i]);
            if(source>limit)original|=1u<<(2*i);
            if(source< -limit)original|=2u<<(2*i);
            if(native>limit)flags|=1u<<(2*i);
            if(native< -limit)flags|=2u<<(2*i);
        }
        expected_clip_=((r.clip<<6)|original)&0xffffffu;
        native_clip_=((native_clip_<<6)|flags)&0xffffffu;
        ++clips_;pending_=true;
    }
    // AFTER the original ISW.w at 0x4B0. The authenticated program performs
    // exactly CLIP@480 -> FCAND@4A0 -> +32767@4A8 -> this store, no other use.
    void store(std::uint32_t address,const std::uint8_t*mem) noexcept {
        if(!active_)return;
        if(!pending_ || address>=16*kMaxQwc || (address&15) || seen_[address/16] || count_==kMaxQwc) { finish();return; }
        pending_=false;seen_[address/16]=true;
        const auto expected=32767u+std::uint32_t((expected_clip_&0x3ffffu)!=0);
        // GS narrows PACKED X/Y to 16 bits. Source ADC may be the only thing
        // suppressing a wrapped FTOI result, so never revive those vertices.
        if(word(mem+address)>65535u || word(mem+address+4)>65535u || word(mem+address+12)!=expected) { finish();return; }
        auto&r=records_[count_++];r.address=address;
        std::memcpy(r.bytes.data(),mem+address,16);
        // The first two vertices cannot borrow uncertified history or a
        // carried triangle from an earlier packet/program.
        r.allow=clips_>=3 && expected==32768u && !(native_clip_&0x3ffffu);
    }
    bool seal(const std::uint8_t*mem,std::uint32_t first,std::uint32_t count,Message&out) noexcept {
        if(!active_ || pending_ || !count_ || clips_!=count_ || !count || count>kMaxQwc || first>=kMaxQwc || serial_==UINT64_MAX) { finish();return false; }
        Message next{};next.epoch=epoch_;next.serial=serial_+1;next.qwc=count;
        for(std::uint32_t i=0;i<count;++i)std::memcpy(next.stream.data()+16*i,mem+16*((first+i)%kMaxQwc),16);
        if(!source_sequence(next,first)) { finish();return false; }
        bool any=false;
        for(std::uint32_t i=0;i<count_;++i) {
            const auto&r=records_[i];
            if(std::memcmp(mem+r.address,r.bytes.data(),16)) { finish();return false; }
            if(!r.allow)continue;
            const auto offset=(r.address/16+kMaxQwc-first)%kMaxQwc;
            if(offset>=count) { finish();return false; }
            next.allow_native[offset]=1;any=true;
        }
        finish();
        if(!any || !valid_message(next))return false;
        ++serial_;out=next;return true;
    }
private:
    // The input owns GIF tags, so authenticating the microcode alone does not
    // authenticate how GS assembles its vertices. Bind the entire XYZ sequence
    // to the ordered CLIP/store witnesses, including the two unmarked vertices
    // of every recovered triangle. Only the proven ST/RGBA/XYZ list/strip layout
    // is accepted; a fan would use a different anchor after its first triangle.
    bool source_sequence(const Message&m,std::uint32_t first) const noexcept {
        std::uint32_t pos=0;
        while(pos<m.qwc) {
            const auto tag=dword(m.stream.data()+16*pos),regs=dword(m.stream.data()+16*pos+8);
            const auto loops=std::uint32_t(tag&32767),flg=std::uint32_t((tag>>58)&3),nreg=std::uint32_t(tag>>60);
            ++pos;
            if(flg || !nreg || loops*nreg>m.qwc-pos)return false;
            if(nreg==1 && regs==0xE && !(tag&32768)) {
                // A+D state setup may precede the vertex tag, but cannot add
                // unobserved XYZ vertices to the same authenticated packet.
                for(std::uint32_t i=0;i<loops;++i) {
                    const auto address=word(m.stream.data()+16*(pos+i)+8)&255u;
                    if(address==4 || address==5 || address==12 || address==13)return false;
                }
                pos+=loops;continue;
            }
            const auto prim=std::uint32_t((tag>>47)&7);
            // This producer writes the whole fourth word as 32767/32768.
            // XYZF2 would interpret part of that word as fog, so its recovery
            // needs a separate fog proof; this registry accepts XYZ2 only.
            if(nreg!=3 || regs!=0x512 || !(tag&(1ull<<46)) ||
               (prim!=3 && prim!=4) || !(tag&32768) || loops!=count_ || pos+3*loops!=m.qwc)return false;
            for(std::uint32_t i=0;i<loops;++i)
                if(records_[i].address!=16*((first+pos+3*i+2)%kMaxQwc))return false;
            return true;
        }
        return false;
    }
    struct Record { std::uint32_t address{};std::array<std::uint8_t,16> bytes{};bool allow{}; };
    std::array<Record,kMaxQwc>records_{};
    std::array<bool,kMaxQwc>seen_{};
    std::uint64_t serial_{},epoch_{1};
    std::uint32_t count_{},clips_{},expected_clip_{},native_clip_{};
    bool active_{},pending_{},exhausted_{};
};
}
