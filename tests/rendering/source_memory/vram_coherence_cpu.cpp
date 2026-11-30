// Run the complete production transfer and palette owner. Only the WebGPU
// execution boundary is interpreted; expected bytes use the independent GS
// software pixel writer, never cache identities or certificate storage.
#define main upload_fixture_main
#include "../../gpu_upload_batch_cpu.cpp"
#undef main

namespace coherence {
using namespace fake;
std::uint32_t seed=0x1729babe;
std::uint32_t random_word(){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}

void uploads() {
    reverse_upload_records=true;
    for(auto psm:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S,PSMZ32,PSMZ24,PSMZ16,PSMZ16S,PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) {
        for(unsigned iteration=0;iteration<24;++iteration) {
            const unsigned bp=iteration%3==0?16383:iteration%3==1?31:0;
            const auto target=state(psm,bp,2,iteration==23?2047:random_word()%80,
                                   iteration==22?2047:random_word()%80,1+random_word()%128,1+random_word()%12);
            const auto pixels=unsigned(target.trxreg&0xffffffffu)*unsigned(target.trxreg>>32);
            const auto data=bytes((std::size_t(pixels)*ps2::gs::bits_per_pixel(psm)+7)/8,random_word());
            const auto initial=snapshot();reference(target,data);const auto expected=snapshot();
            std::memcpy(ps2::gs::memory(),initial.data(),initial.size());
            feed(target,data,true);finish();
            check(snapshot()==expected,"format-sensitive upload changed aliased or preserved bits");
        }
    }
}

void palettes() {
    std::vector<std::uint32_t> expected(512);
    for(unsigned k=0;k<expected.size();++k)put(g_clut,g_clut_slot*512+k,expected[k]=0x81550000u+k);
    for(auto psm:{PSMCT32,PSMCT16,PSMCT16S})
    for(unsigned csm:{0u,1u})for(unsigned eight:{0u,1u})
    for(unsigned bp:{0u,31u,16383u})for(unsigned csa:{0u,15u,31u}) {
        const unsigned bw=csm?2:1,first_x=csm?63*16:0,y=csm?1023:0;
        const auto tex=std::uint64_t(eight?PSMT8:PSMT4)<<20|std::uint64_t(bp)<<37|
                       std::uint64_t(psm)<<51|std::uint64_t(csm)<<55|std::uint64_t(csa)<<56;
        const auto tc=2ull|63ull<<6|1023ull<<12;
        const auto load=[&] {
            for(unsigned k=0;k<(eight?256u:16u);++k) {
                const auto j=eight?(k&~24u)|((k&8u)<<1)|((k&16u)>>1):k;
                const auto x=csm?first_x+k:eight?j%16:k%8;
                const auto py=csm?y:eight?j/16:k/8;
                const auto slot=csm?(csa*16+k)%512:eight?k:(csa%16)*16+k;
                expected[slot]=read_pixel(psm,bp,bw,x,py);
            }
            load_clut(tex,tc);finish();
            for(unsigned k=0;k<expected.size();++k)
                check(word(g_clut,g_clut_slot*512+k)==expected[k],"palette reload changed source or inherited raw entries");
        };
        load();load(); // same semantic load may be recomputed or reused
        const auto k=eight?255u:15u;
        const auto j=eight?(k&~24u)|((k&8u)<<1)|((k&16u)>>1):k;
        const auto x=csm?first_x+k:eight?j%16:k%8,py=csm?y:eight?j/16:k/8;
        // Last palette pixel can be on another page or across physical wrap.
        // Its byte change must reach the next reader, including CT24 aliases.
        const auto source=state(psm==PSMCT32?PSMCT24:psm,bp,bw,x,py,1,1);
        const auto payload=bytes(psm==PSMCT32?3:2,random_word());
        feed(source,payload);finish();load();
        reset_source_identities();load();
    }
}
}
int main(){try {
    fake::init();coherence::uploads();coherence::palettes();
    std::printf("VRAM coherence: all 13 GS formats, physical aliases, last-page palettes and inherited bytes PASS (%d checks)\n",fake::checks);
    return 0;
}catch(const std::exception&e){std::fprintf(stderr,"VRAM coherence: %s\n",e.what());return 1;}}
