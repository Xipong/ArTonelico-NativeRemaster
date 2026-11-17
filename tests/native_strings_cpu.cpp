#include "at1_native_strings.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
unsigned polls=0,native_chunks=0;
bool preempt(Cpu&){++polls;return true;}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("unexpected device byte");}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("unexpected device word");}
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("unexpected device vector");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
unsigned skip(Cpu &c,unsigned stride){auto n=at1_native_strings::skip_nonzero(c,stride);native_chunks+=n;return n;}
}
#include "native_strings_aot.inc"
int main(int argc,char**argv){try{
    using namespace ps2;unsigned checks=0,cases=0;
    auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("strings check "+std::to_string(checks)+" case "+std::to_string(cases));};
    check(argc==2);std::ifstream file(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(file)),{});
    auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
    for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
    std::mt19937 random(77064);std::vector<std::uint8_t>before(kRamSize);
    const unsigned lengths[]{0,1,7,8,15,16,17,31,32,63,255,256,257,1025,4096};
    const int budgets[]{-1,0,1,6,7,8,9,17,32,64,100000};
    auto run=[&](unsigned pointer,unsigned length,int budget){
        ++cases;for(unsigned i=0;i<length+32&&pointer+i<kRamSize;++i)g_ram[pointer+i]=std::uint8_t(1+random()%255);g_ram[pointer+length]=0;
        Cpu original;auto *raw=reinterpret_cast<std::uint8_t*>(&original);for(unsigned i=0;i<sizeof original;++i)raw[i]=std::uint8_t(random());
        original.r[0]={};original.r[4].d[0]=pointer;original.r[31].d[0]=0xdead0000;original.pc=0x3d7064;original.budget=budget;
        Cpu native=original;std::copy_n(g_ram,kRamSize,before.begin());
        unsigned turns=0;
        do {
            const auto old_polls=polls;original_aot::run(original);const auto expected_polls=polls-old_polls;
            const auto native_polls=polls;native_aot::run(native);
            check(polls-native_polls==expected_polls);
            check(!std::memcmp(&original,&native,sizeof(Cpu)));
            if(original.pc==0xdead0000)break;
            check(original.pc&kUnwind);original.pc&=~kUnwind;native.pc&=~kUnwind;
            original.budget=native.budget=int(7+random()%300);check(++turns<2000);
        }while(true);
        check(original.r[2].d[0]==length);check(std::equal(before.begin(),before.end(),g_ram));
    };
    for(unsigned offset=0;offset<16;++offset)for(auto length:lengths)run(0x1a00000+offset,length,budgets[random()%std::size(budgets)]);
    for(auto budget:budgets)for(unsigned offset:{0u,1u,8u})run(0x1a00000+offset,4096,budget);
    for(unsigned i=0;i<200;++i)run(0x1a00000+random()%16,random()%8192,budgets[random()%std::size(budgets)]);
    for(unsigned length:{0u,1u,7u,8u,15u,16u,127u})run(kRamSize-length-1,length,100000);
    check(native_chunks>1000);
    std::fill_n(g_ram+0x1a00000,4096,0xff);
    // Invalid ABI/constants/instructions are atomic refusals; no device reads.
    for(unsigned stride:{1u,8u,16u}){
        Cpu c{};c.budget=1000;c.r[4].d[0]=0x1a00000;c.r[5].d[0]=0x1a00000;
        c.r[6].d[0]=0x0101010101010101ull;c.r[8].d[0]=c.r[8].d[1]=0x0101010101010101ull;c.r[9].d[0]=c.r[9].d[1]=0x8080808080808080ull;
        if(stride==8)c.r[4].d[0]=0x8080808080808080ull;
        auto saved=c;check(at1_native_strings::skip_nonzero(c,stride)>0);c=saved;g_watch_on=true;check(!at1_native_strings::skip_nonzero(c,stride)&&!std::memcmp(&c,&saved,sizeof c));g_watch_on=false;
        c=saved;c.budget=0;auto low=c;check(!at1_native_strings::skip_nonzero(c,stride)&&!std::memcmp(&c,&low,sizeof c));
        c=saved;c.r[stride==1?4:5].d[0]=0x100000000ull+0x1a00000;auto alias=c;check(!at1_native_strings::skip_nonzero(c,stride)&&!std::memcmp(&c,&alias,sizeof c));
        unsigned pc=stride==1?0x3d7178:stride==8?0x3d7158:0x3d70dc;auto byte=g_ram[pc];g_ram[pc]^=1;c=saved;
        check(!at1_native_strings::skip_nonzero(c,stride)&&!std::memcmp(&c,&saved,sizeof c));g_ram[pc]=byte;
        if(stride!=1){c=saved;c.r[stride==8?6:8].d[0]^=1;auto bad=c;check(!at1_native_strings::skip_nonzero(c,stride)&&!std::memcmp(&c,&bad,sizeof c));}
    }
    std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"native_chunks\":"<<native_chunks<<",\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
