#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <ostream>

namespace ps2::at1_native_music {
// Composition order preserves one owner and all original hook call sites.
#include "at1_audio_guest_read.inc"
#include "at1_audio_trace.inc"

#include "at1_audio_replacement.inc"

// Retail ADX decoder's two-sample recurrence. Keep the original tail store,
// backedge/preemption, block framing, queue ownership and ADXT state machine.
// A false return is transactional: original generated instructions run unchanged.
bool decode_adx_pair(Cpu &c) {
    constexpr std::uint32_t code[]{0x91a30000u, 0x25ad0001u, 0x020e1018u, 0x00a0702du, 0x72252018u, 0x00031e00u, 0x00032f03u, 0x00031e03u, 0x00af2818u, 0x020ec018u, 0x00822021u, 0x3062000fu, 0x00042303u, 0x00021080u, 0x00852021u, 0x004b6021u, 0x00891021u, 0x28838000u, 0x0102102bu, 0x0324282au, 0x10400004u, 0x38630000u, 0x0325200bu, 0x24028000u, 0x0043200bu, 0x0080282du, 0x8d830000u, 0x02251018u, 0xa4c50000u, 0x006f2018u, 0x00a0702du, 0x24c60002u, 0x00581021u, 0x00021303u, 0x00442021u, 0x00891821u, 0x28828000u, 0x0103182bu, 0x0324282au, 0x10600004u, 0x384c0000u, 0x0325200bu, 0x24028000u, 0x004c200bu};
    constexpr std::int32_t nibble_table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[13].d[0], output=c.r[6].d[0];
    if (g_watch_on || input>=kRamSize || output<0x3e6d30 ||
        output>kRamSize-4 || (output&1) ||
        (output<0xa73708 && output+4>0xa736c8) ||
        c.r[11].d[0]!=0xa736c8 || c.r[8].d[0]!=65535 ||
        c.r[9].d[0]!=32768 || c.r[25].d[0]!=32767 ||
        c.r[15].d[0]<1 || c.r[15].d[0]>32768 ||
        c.budget < -2147483604 ||
        std::memcmp(PS2_RAM+0x3bfeb8,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,nibble_table,sizeof nibble_table)) return false;
    for (const unsigned r : {5u,14u,16u,17u})
        if (c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    // Explicit signed 32-bit wrapping matches EE ADDU even at predictor overflow.
    const auto signed32=[](std::uint32_t v) { return std::bit_cast<std::int32_t>(v); };
    const auto sum=[&](std::int32_t a,std::int32_t b) {
        return signed32(std::uint32_t(a)+std::uint32_t(b));
    };
    const auto shift12=[](std::int32_t v) {
        return std::int32_t(v>=0 ? v/4096 : -((-std::int64_t(v)+4095)/4096));
    };
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const std::int32_t h1=c.r[5].sd[0], h2=c.r[14].sd[0];
    const std::int32_t c1=c.r[17].sd[0], c2=c.r[16].sd[0], scale=c.r[15].d[0];
    const unsigned packed=PS2_RAM[input];
    const std::int32_t hi=nibble_table[packed>>4], lo=nibble_table[packed&15];
    const auto first_raw=sum(shift12(sum(c1*h1,c2*h2)),hi*scale);
    const auto first=std::clamp(first_raw,-32768,32767);
    const auto second_raw=sum(shift12(sum(c1*first,c2*h1)),lo*scale);
    const auto second=std::clamp(second_raw,-32768,32767);
    const bool first_clip=first_raw<-32768 || first_raw>32767;
    const bool second_clip=second_raw<-32768 || second_raw>32767;
    const auto sample=std::int16_t(first);
    std::memcpy(PS2_RAM+output,&sample,sizeof sample);
    // Architectural scratch registers and both multiply pipelines survive the
    // shortcut exactly, not merely the ABI return value or generated PCM.
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(1,std::int64_t(c1)*h1);
    hilo(0,std::int64_t(lo)*scale);
    set(2,second_clip ? -32768 : std::int32_t(second_raw<-32768));
    c.r[3].d[0]=second_clip;
    set(4,second);
    c.r[5].d[0]=second_raw>32767;
    set(6,std::uint32_t(output)+2);
    c.r[12].d[0]=second_raw<-32768;
    set(13,std::uint32_t(input)+1);
    set(14,first);
    set(24,c2*h1);
    c.budget-=38+3*int(first_clip)+3*int(second_clip);
    return true;
}

// Stereo pair from the retail decoder selected by 0x3c06d8. The original tail
// writes the second samples and owns the loop/preemption and block transitions.
bool decode_adx_stereo_pair(Cpu &c) {
    constexpr std::uint32_t code[]{0x91e30000u,0x24a1018u,0x726d2018u,0x91e60012u,0x31e00u,0x1a0502du,0x32f03u,0x63600u,0xb72818u,0x36603u,0x822021u,0x3182000fu,0x61f03u,0x63603u,0x42303u,0x746018u,0x3c0300a7u,0x852821u,0x21080u,0x246336c8u,0x435821u,0xb61021u,0x28a38000u,0x2a2102bu,0x24a8818u,0x25ef0001u,0x305202au,0x38630000u,0x10400004u,0x30c9000fu,0x304280bu,0x24028000u,0x43280bu,0x2502018u,0x1c0802du,0x726e1018u,0xa0682du,0x26d1818u,0x2503818u,0x1a0502du,0x441021u,0x21303u,0x711821u,0x4c2821u,0x33303u,0xb61821u,0x28a28000u,0x2a3182bu,0x305202au,0x10600004u,0x384c0000u,0x304280bu,0x24028000u,0x4c280bu,0x8d6c0000u,0xa0702du,0x26e1018u,0x3c0500a7u,0x1972018u,0x24a536c8u,0x91880u,0xa72d0000u,0x651821u,0x1c0802du,0x471021u,0xa50e0000u,0xc42821u,0x8c660000u,0x26303u,0xb61021u,0x28a38000u,0x2a2102bu,0x27390002u,0x25080002u,0xd43018u,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0682du,0x1862821u,0xb61021u,0x28a38000u,0x2a2102bu,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[15].d[0], left=c.r[25].d[0], right=c.r[8].d[0];
    const auto destination=[](std::uint64_t p) {
        return p>=0x3e6d30 && p<=kRamSize-4 && !(p&1) &&
            !(p<0xa73708 && p+4>0xa736c8);
    };
    if (g_watch_on || input>kRamSize-19 || !destination(left) || !destination(right) ||
        c.r[21].d[0]!=65535 || c.r[22].d[0]!=32768 || c.r[24].d[0]!=32767 ||
        c.budget < -2147483556 ||
        std::memcmp(PS2_RAM+0x3c04e8,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for (unsigned r : {10u,13u,14u,16u,18u,19u})
        if (c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    for (unsigned r : {20u,23u})
        if (c.r[r].d[0]<1 || c.r[r].d[0]>32768) return false;
    const auto signed32=[](std::uint32_t v) { return std::bit_cast<std::int32_t>(v); };
    const auto sum=[&](std::int32_t a,std::int32_t b) {
        return signed32(std::uint32_t(a)+std::uint32_t(b));
    };
    const auto shift12=[](std::int32_t v) {
        return std::int32_t(v>=0 ? v/4096 : -((-std::int64_t(v)+4095)/4096));
    };
    const auto clamp=[](std::int32_t v){return std::clamp(v,-32768,32767);};
    const auto clips=[](std::int32_t v){return v<-32768 || v>32767;};
    const std::int32_t c1=c.r[19].sd[0], c2=c.r[18].sd[0];
    const std::int32_t lh1=c.r[13].sd[0], lh2=c.r[10].sd[0];
    const std::int32_t rh1=c.r[14].sd[0], rh2=c.r[16].sd[0];
    const std::int32_t ls=c.r[23].d[0], rs=c.r[20].d[0];
    const unsigned lb=PS2_RAM[input], rb=PS2_RAM[input+18];
    const auto l1raw=sum(shift12(sum(c1*lh1,c2*lh2)),table[lb>>4]*ls);
    const auto r1raw=sum(shift12(sum(c1*rh1,c2*rh2)),table[rb>>4]*rs);
    const auto l1=clamp(l1raw), r1=clamp(r1raw);
    const auto l2raw=sum(shift12(sum(c1*l1,c2*lh1)),table[lb&15]*ls);
    const auto r2prediction=shift12(sum(c1*r1,c2*rh1));
    const auto r2raw=sum(r2prediction,table[rb&15]*rs);
    const auto lsample=std::int16_t(l1), rsample=std::int16_t(r1);
    std::memcpy(PS2_RAM+left,&lsample,2);
    std::memcpy(PS2_RAM+right,&rsample,2);
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(table[rb&15])*rs);
    hilo(1,std::int64_t(c1)*rh1);
    set(2,clips(r2raw) ? -32768 : 0);
    c.r[3].d[0]=r2raw<-32768;
    c.r[4].d[0]=r2raw>32767;
    set(5,clamp(r2raw));
    set(6,table[rb&15]*rs);
    set(7,c2*rh1);
    set(8,std::uint32_t(right)+2);
    c.r[9].d[0]=rb&15;
    set(10,l1);
    set(11,0xa736c8+4*(lb&15));
    set(12,r2prediction);
    set(13,clamp(l2raw));
    set(14,r1);
    set(15,std::uint32_t(input)+1);
    set(16,r1);
    set(17,c2*lh1);
    set(25,std::uint32_t(left)+2);
    c.budget-=80+3*(int(clips(l1raw))+int(clips(r1raw))+int(clips(l2raw))+int(clips(r2raw)));
    return true;
}

namespace {
struct AdxHistory { std::int32_t newest, older; };
struct AdxCoefficients { std::int32_t newest, older; };
struct AdxBlockHeader {
    std::uint16_t scale, next_seed;
    bool end;
    static AdxBlockHeader read(const std::uint8_t *bytes, std::uint16_t seed,
                              std::int16_t multiplier, std::int16_t increment) {
        const unsigned header=(unsigned(bytes[0])<<8)|bytes[1];
        const auto next=std::int32_t(seed)*multiplier+std::int32_t(increment);
        return {std::uint16_t(((header^seed)&8191)+1),
                std::uint16_t(std::uint32_t(next)&32767),bool(header&32768)};
    }
};
struct AdxDecodedPair {
    std::int32_t first, second, raw_first, raw_second;
    std::int32_t old_newest, low_delta;
};
struct AdxDecodedBlock {
    std::array<std::int16_t,32> pcm;
    AdxHistory history;
    AdxDecodedPair final_pair;
    int cycles;
};
AdxDecodedBlock decode_adx_block(const std::uint8_t *payload, std::uint16_t scale,
                                AdxCoefficients coefficients, AdxHistory history) {
    const auto predict=[&](AdxHistory h) {
        const auto wrapped=std::bit_cast<std::int32_t>(
            std::uint32_t(coefficients.newest*h.newest)+
            std::uint32_t(coefficients.older*h.older));
        return std::int32_t(wrapped>=0 ? wrapped/4096 :
            -((-std::int64_t(wrapped)+4095)/4096));
    };
    const auto delta=[](unsigned nibble){return int(nibble)-int(nibble>=8)*16;};
    AdxDecodedBlock block{};
    block.cycles=24; // source header, scale/seed setup
    for(unsigned i=0;i<16;++i) {
        const auto old_newest=history.newest;
        const auto raw_first=predict(history)+delta(payload[i]>>4)*int(scale);
        const auto first=std::clamp(raw_first,-32768,32767);
        history={first,old_newest};
        const auto low=delta(payload[i]&15);
        const auto raw_second=predict(history)+low*int(scale);
        const auto second=std::clamp(raw_second,-32768,32767);
        history={second,first};
        block.pcm[2*i]=std::int16_t(first);
        block.pcm[2*i+1]=std::int16_t(second);
        block.final_pair={first,second,raw_first,raw_second,old_newest,low};
        block.cycles+=43+3*int(first!=raw_first)+3*int(second!=raw_second);
    }
    block.history=history;
    return block;
}
}

// Fast path for one complete mono block. A conservative cycle gate proves no
// source backedge can preempt; all less certain state keeps the original loop.
bool decode_adx_mono_block(Cpu &c) {
    constexpr std::uint32_t code[]{0x91a40001u,0x31a00u,0x7e1824u,0x832025u,0x42400u,0x42403u,0x30838000u,0x14600048u,0x140102du,0x96420000u,0x25ad0002u,0x34098000u,0x3408ffffu,0x563818u,0x821026u,0x30421fffu,0x24197fffu,0x244f0001u,0x26eb36c8u,0xf51821u,0x2407001eu,0x30637fffu,0xa6430000u,0x0u,0x91a30000u,0x25ad0001u,0x20e1018u,0xa0702du,0x72252018u,0x31e00u,0x32f03u,0x31e03u,0xaf2818u,0x20ec018u,0x822021u,0x3062000fu,0x42303u,0x21080u,0x852021u,0x4b6021u,0x891021u,0x28838000u,0x102102bu,0x324282au,0x10400004u,0x38630000u,0x325200bu,0x24028000u,0x43200bu,0x80282du,0x8d830000u,0x2251018u,0xa4c50000u,0x6f2018u,0xa0702du,0x24c60002u,0x581021u,0x21303u,0x442021u,0x891821u,0x28828000u,0x103182bu,0x324282au,0x10600004u,0x384c0000u,0x325200bu,0x24028000u,0x4c200bu,0x80282du,0x24e7fffeu,0xa4c50000u,0x4e1ffd0u,0x24c60002u};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[13].d[0], output=c.r[6].d[0], seed_address=c.r[18].d[0];
    const auto mutable_ram=[](std::uint64_t p,unsigned size) {
        return p>=0x3e6d30 && p<=kRamSize-size && !(p&1) &&
            !(p<0xa73708 && p+size>0xa736c8);
    };
    const auto overlaps=[](std::uint64_t a,unsigned an,std::uint64_t b,unsigned bn) {
        return a<b+bn && b<a+an;
    };
    if (g_watch_on || c.budget<808 || input>kRamSize-18 || (input&1) ||
        !mutable_ram(output,64) || !mutable_ram(seed_address,2) ||
        overlaps(input,18,output,64) || overlaps(input,18,seed_address,2) ||
        overlaps(output,64,seed_address,2) ||
        c.r[30].sd[0]!=-256 || c.r[23].d[0]!=0xa70000 ||
        std::memcmp(PS2_RAM+0x3bfe58,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for(unsigned r:{5u,14u,16u,17u,21u,22u})
        if(c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    std::uint16_t prefetched,seed;
    std::memcpy(&prefetched,PS2_RAM+input,2);
    if(c.r[3].d[0]!=prefetched) return false;
    std::memcpy(&seed,PS2_RAM+seed_address,2);
    const auto header=AdxBlockHeader::read(PS2_RAM+input,seed,
        std::int16_t(c.r[22].sd[0]),std::int16_t(c.r[21].sd[0]));
    if(header.end) return false;
    const AdxCoefficients coefficients{std::int32_t(c.r[17].sd[0]),std::int32_t(c.r[16].sd[0])};
    const auto block=decode_adx_block(PS2_RAM+input+2,header.scale,coefficients,
        {std::int32_t(c.r[5].sd[0]),std::int32_t(c.r[14].sd[0])});
    // All validation and computation complete before the first guest mutation.
    std::memcpy(PS2_RAM+seed_address,&header.next_seed,2);
    std::memcpy(PS2_RAM+output,block.pcm.data(),64);
    const auto &last=block.final_pair;
    const auto signed32=[](std::uint32_t v){return std::bit_cast<std::int32_t>(v);};
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(last.low_delta)*header.scale);
    hilo(1,std::int64_t(coefficients.newest)*last.old_newest);
    const bool clipped=last.second!=last.raw_second;
    set(2,clipped ? -32768 : 0);
    c.r[3].d[0]=clipped;
    set(4,last.second);
    set(5,block.history.newest);
    set(6,std::uint32_t(output)+64);
    set(7,-2);
    c.r[8].d[0]=65535;c.r[9].d[0]=32768;
    set(11,0xa736c8);
    c.r[12].d[0]=last.raw_second<-32768;
    set(13,std::uint32_t(input)+18);
    set(14,block.history.older);
    set(15,header.scale);
    set(24,coefficients.older*last.old_newest);
    set(25,32767);
    c.budget-=block.cycles;
    return true;
}

// One two-channel block, admitted only when all original inner backedges have
// nonnegative budget. The original outer loop still owns the next block.
bool decode_adx_stereo_block(Cpu &c) {
    constexpr std::uint32_t code[]{0x95e30000u,0x2406ff00u,0x91e40001u,0x31a00u,0x8fa50014u,0x661824u,0x832025u,0x51040u,0x42400u,0x42c03u,0x30a38000u,0x14600099u,0x8fa40014u,0x8fa20070u,0x8fa60010u,0x94430000u,0xc00013u,0x8fa6000cu,0x41040u,0x70662000u,0xa31826u,0x30631fffu,0x2405ff00u,0x24770001u,0x8fa30070u,0x30867fffu,0xa4660000u,0x95e30012u,0x91e40013u,0x31a00u,0x651824u,0x832025u,0x42400u,0x42c03u,0x30a38000u,0x14600081u,0x8fa30010u,0x25ef0002u,0x8fa40070u,0x34168000u,0x600013u,0x8fa3000cu,0x3415ffffu,0x24187fffu,0x70661000u,0xa61826u,0x30631fffu,0x241e001eu,0x24740001u,0x30427fffu,0xa4820000u,0x0u,0x91e30000u,0x24a1018u,0x726d2018u,0x91e60012u,0x31e00u,0x1a0502du,0x32f03u,0x63600u,0xb72818u,0x36603u,0x822021u,0x3182000fu,0x61f03u,0x63603u,0x42303u,0x746018u,0x3c0300a7u,0x852821u,0x21080u,0x246336c8u,0x435821u,0xb61021u,0x28a38000u,0x2a2102bu,0x24a8818u,0x25ef0001u,0x305202au,0x38630000u,0x10400004u,0x30c9000fu,0x304280bu,0x24028000u,0x43280bu,0x2502018u,0x1c0802du,0x726e1018u,0xa0682du,0x26d1818u,0x2503818u,0x1a0502du,0x441021u,0x21303u,0x711821u,0x4c2821u,0x33303u,0xb61821u,0x28a28000u,0x2a3182bu,0x305202au,0x10600004u,0x384c0000u,0x304280bu,0x24028000u,0x4c280bu,0x8d6c0000u,0xa0702du,0x26e1018u,0x3c0500a7u,0x1972018u,0x24a536c8u,0x91880u,0xa72d0000u,0x651821u,0x1c0802du,0x471021u,0xa50e0000u,0xc42821u,0x8c660000u,0x26303u,0xb61021u,0x28a38000u,0x2a2102bu,0x27390002u,0x25080002u,0xd43018u,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0682du,0x1862821u,0xb61021u,0x28a38000u,0x2a2102bu,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0702du,0x27defffeu,0xa72d0000u,0x27390002u,0xa50e0000u,0x7c1ff9eu,0x25080002u};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[15].d[0], left=c.r[25].d[0], right=c.r[8].d[0], stack=c.r[29].d[0];
    const auto mutable_ram=[](std::uint64_t p,unsigned size) {
        return p>=0x3e6d30 && p<=kRamSize-size && !(p&1) &&
            !(p<0xa73708 && p+size>0xa736c8);
    };
    const auto overlaps=[](std::uint64_t a,unsigned an,std::uint64_t b,unsigned bn) {
        return a<b+bn && b<a+an;
    };
    if (g_watch_on || c.budget<1636 || input>kRamSize-36 || (input&1) ||
        stack>kRamSize-116 || (stack&3) ||
        !mutable_ram(left,64) || !mutable_ram(right,64) ||
        overlaps(input,36,left,64) || overlaps(input,36,right,64) ||
        overlaps(left,64,right,64) ||
        std::memcmp(PS2_RAM+0x3c0418,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for(unsigned r:{10u,13u,14u,16u,18u,19u})
        if(c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    std::uint32_t seed_address;
    std::int32_t multiplier,increment;
    std::memcpy(&seed_address,PS2_RAM+stack+112,4);
    std::memcpy(&multiplier,PS2_RAM+stack+12,4);
    std::memcpy(&increment,PS2_RAM+stack+16,4);
    if(!mutable_ram(seed_address,2) || overlaps(seed_address,2,input,36) ||
        overlaps(seed_address,2,left,64) || overlaps(seed_address,2,right,64) ||
        overlaps(seed_address,2,stack,116) ||
        multiplier<-32768 || multiplier>32767 || increment<-32768 || increment>32767)
        return false;
    std::uint16_t seed;
    std::memcpy(&seed,PS2_RAM+seed_address,2);
    const auto lh=AdxBlockHeader::read(PS2_RAM+input,seed,std::int16_t(multiplier),std::int16_t(increment));
    const auto rh=AdxBlockHeader::read(PS2_RAM+input+18,lh.next_seed,std::int16_t(multiplier),std::int16_t(increment));
    if(lh.end || rh.end) return false;
    const AdxCoefficients coefficients{std::int32_t(c.r[19].sd[0]),std::int32_t(c.r[18].sd[0])};
    const auto l=decode_adx_block(PS2_RAM+input+2,lh.scale,coefficients,
        {std::int32_t(c.r[13].sd[0]),std::int32_t(c.r[10].sd[0])});
    const auto r=decode_adx_block(PS2_RAM+input+20,rh.scale,coefficients,
        {std::int32_t(c.r[14].sd[0]),std::int32_t(c.r[16].sd[0])});
    const unsigned left_low=PS2_RAM[input+17]&15, right_low=PS2_RAM[input+35]&15;
    std::memcpy(PS2_RAM+seed_address,&rh.next_seed,2);
    std::memcpy(PS2_RAM+left,l.pcm.data(),64);
    std::memcpy(PS2_RAM+right,r.pcm.data(),64);
    const auto &last=r.final_pair;
    const auto signed32=[](std::uint32_t v){return std::bit_cast<std::int32_t>(v);};
    const auto set=[&](unsigned reg,std::int32_t v){c.r[reg].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(last.low_delta)*rh.scale);
    hilo(1,std::int64_t(coefficients.newest)*last.old_newest);
    set(2,last.second!=last.raw_second ? -32768 : 0);
    c.r[3].d[0]=last.raw_second<-32768;
    c.r[4].d[0]=last.raw_second>32767;
    set(5,last.second);
    set(6,last.low_delta*rh.scale);
    set(7,coefficients.older*last.old_newest);
    set(8,std::uint32_t(right)+64);
    c.r[9].d[0]=right_low;
    set(10,l.history.older);
    set(11,0xa736c8+4*left_low);
    set(12,last.raw_second-last.low_delta*rh.scale);
    set(13,l.history.newest);
    set(14,r.history.newest);
    set(15,std::uint32_t(input)+18);
    set(16,r.history.older);
    set(17,coefficients.older*l.final_pair.old_newest);
    set(20,rh.scale);
    c.r[21].d[0]=65535;c.r[22].d[0]=32768;
    set(23,lh.scale);set(24,32767);
    set(25,std::uint32_t(left)+64);
    set(30,-2);
    // Mono typed blocks include 2*24 header cycles and 2*43 per pair;
    // stereo source has 52 header cycles and 87 per two-channel pair.
    c.budget-=l.cycles+r.cycles+20;
    return true;
}
}

#include "at1_audio_loop.inc"
