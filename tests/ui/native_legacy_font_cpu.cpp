// Original EE classifier, alternate-font dispatch/width and whole-string measure.
// CPU/RAM only; neither a replacement draw path nor GS acceptance.
#include "at1_story_controls.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace ps2;
namespace story = ps2::at1_story_controls;
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base{},g_watch_end{};
[[noreturn]] void omitted(){throw std::runtime_error("unexpected native side effect");}
void watch_hit(std::uint32_t,std::uint32_t,const char*){omitted();}
std::uint8_t slow_ld8(std::uint32_t){omitted();}
std::uint16_t slow_ld16(std::uint32_t){omitted();}
std::uint32_t slow_ld32(std::uint32_t){omitted();}
std::uint64_t slow_ld64(std::uint32_t){omitted();}
void slow_ld128(std::uint32_t,Reg128&){omitted();}
void slow_st8(std::uint32_t,std::uint8_t){omitted();}
void slow_st16(std::uint32_t,std::uint16_t){omitted();}
void slow_st32(std::uint32_t,std::uint32_t){omitted();}
void slow_st64(std::uint32_t,std::uint64_t){omitted();}
void slow_st128(std::uint32_t,const Reg128&){omitted();}
bool preempt(Cpu&){omitted();}
void breakpoint(Cpu&,std::uint32_t){omitted();}
std::uint32_t cfc2(Cpu&,std::uint32_t){omitted();}
}
namespace ps2::at1_text { bool observe(Cpu&,std::uint32_t){return false;} }

namespace {
void check(bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);}
constexpr unsigned object=0x1700000, context=0x1740000, text=0x1750000, consumed=0x1760000;
void call(Cpu &c,unsigned pc){
    c.r[28].w[0]=0xa7ea70; c.r[29].w[0]=0x1800000; c.r[31].w[0]=0x1fff000;
    c.pc=pc; c.budget=5000000;
    dispatch(c,0,0); check(c.pc==0x1fff000,"native return");
}
std::span<const std::uint8_t> bytes(const std::string &s){
    return {reinterpret_cast<const std::uint8_t*>(s.data()),s.size()};
}
void install(const std::string &s){
    check(s.size()<1024,"fixture buffer");
    std::fill_n(g_ram+text,1024,0); std::memcpy(g_ram+text,s.data(),s.size());
}
void fresh(unsigned scale,unsigned d){
    Cpu c{};
    std::fill_n(g_ram+object,180,0); std::fill_n(g_ram+context,2200,0);
    c.r[4].w[0]=object; call(c,0x131a8c);
    st32(object,text); st16(object+22,d); st16(object+24,352); st8(object+30,255);
    st16(object+130,313); st16(object+174,scale); st16(object+176,175);
    st16(context+60,37); st16(context+62,250); // deliberately unlike the global scales
    st32(context+16,10); st32(context+48,7); st32(context+52,2);
}
unsigned compare(const std::string &s,unsigned at,unsigned scale,unsigned d){
    auto token=story::parse_alternate_font(bytes(s),at);
    check(bool(token),"helper must admit source token");
    auto metrics=story::measure_alternate_font(token,scale,d);
    check(bool(metrics),"helper measure");
    install(s); fresh(scale,d); st32(context+36,text+at);
    Cpu c{}; c.r[4].w[0]=consumed; c.r[5].w[0]=text+at; call(c,0x132fec);
    check(c.r[2].w[0]==24 && ld32(consumed)==token.raw.size(),"retail classifier span");
    c={}; c.r[5].w[0]=context; c.r[6].w[0]=object; c.r[7].w[0]=consumed; c.r[8].w[0]=1;
    call(c,0x133128);
    if (ld32(context+16)!=10+metrics->advance_fixed || ld32(context+52)!=2+metrics->columns) {
        std::cerr<<"span="<<token.raw.size()<<" scale="<<scale<<" D="<<d
                 <<" expected="<<metrics->advance_fixed<<"/"<<metrics->columns
                 <<" AOT="<<ld32(context+16)-10<<"/"<<ld32(context+52)-2<<'\n';
        throw std::runtime_error("retail width/columns mismatch");
    }
    check(c.r[2].w[0]==1 && ld32(consumed)==token.raw.size() && ld32(context+48)==7 &&
          ld16(object+130)==313 && ld16(context+60)==37 && ld16(context+62)==250,
          "original handler preserves counters, height and local scale");
    return static_cast<unsigned>(token.raw.size());
}
std::string unhex(const std::string &s){
    check(s.size()%2==0,"fixture hex");
    std::string result;
    for (std::size_t i=0;i<s.size();i+=2) result+=static_cast<char>(std::stoi(s.substr(i,2),nullptr,16));
    return result;
}
void test_bounds(){
    const auto p=[](const std::string &s){return story::parse_alternate_font(bytes(s));};
    check(!p("") && !p("#") && !p(std::string("#\0",2)) && !p("#1") && !p("#1ABC") &&
          !p(std::string("#2ABC\0",6)) && !p(std::string("#0_\0",4)) &&
          !p(std::string("#1\x01\0",4)),"bounds and closed grammar");
    check(!story::parse_alternate_font(bytes("#1"),~std::size_t{}),"offset bound");
    for (unsigned v=1;v<=4;++v)
        check(!story::parse(bytes(std::string("#1A\0",4)),0,v),"default grammar unchanged");
    const auto original=std::string("#1A##CR\0",8), modified=std::string("#1B##CR\0",8),
               other_font=std::string("#0A\0",4), no_separator=std::string("#1ACR\0",6);
    check(story::preserves_alternate_font(p(original),p(original)) &&
          !story::preserves_alternate_font(p(original),p(modified)) &&
          !story::preserves_alternate_font(p(original),p(other_font)) &&
          !story::preserves_alternate_font(p(original),p(no_separator)) &&
          !story::preserves_alternate_font({},{}),"exact source bytes, mode and boundary");
    check(story::parse_alternate_font(bytes(original),3).kind==story::AlternateFontKind::separator &&
          !story::measure_alternate_font(p(original),100,0),"separator and D bound");
    auto max=std::string("#1")+std::string(255,'A')+'\0';
    check(p(max).raw.size()==257 && !p(std::string("#1")+std::string(256,'A')+'\0') &&
          !story::measure_alternate_font(p(max),65535,352),"copy and signed pixel bounds");
    compare(max,0,100,352);
    check(compare(std::string("#1\0A",4),0,100,352)==2 &&
          compare(std::string("#0\x82\xa0\0",5),0,100,352)==2 &&
          compare(no_separator,0,100,352)==5,"NUL, high bit and CR swallowed in an ASCII run");
}
struct RowExtent {std::string_view key; unsigned width, height;};
constexpr std::array<RowExtent,7> extents{{
    {"Event/584.evd:dialogue/9",5088,1056}, {"Event/586.evd:dialogue/6",5088,704},
    {"Event/697.evd:dialogue/8",5120,704}, {"Event/699.evd:dialogue/4",5120,704},
    {"ELF:00932930",30560,704}, {"ELF:00933850",3520,1056}, {"ELF:00930cc0",19760,1760},
}};
}

int main(int argc,char **argv){try{
    check(argc==3,"ELF and case list required"); std::ifstream elf_file(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(elf_file)),{});
    const auto word=[&](unsigned at){check(at+4<=elf.size(),"ELF bounds");
        return unsigned(elf[at])|(unsigned(elf[at+1])<<8)|(unsigned(elf[at+2])<<16)|(unsigned(elf[at+3])<<24);};
    for (unsigned i=0,n=word(44)&0xffff;i<n;++i) {
        unsigned p=word(28)+i*32; if(word(p)!=1)continue;
        unsigned off=word(p+4),va=word(p+8),len=word(p+16);
        check(va+len<=kRamSize && off+len<=elf.size(),"PT_LOAD bounds");
        std::copy_n(elf.data()+off,len,g_ram+va);
    }
    test_bounds();
    for (const auto &[prefix,alphabet] : {std::pair{'0',0x40bef8u},std::pair{'1',0x40be88u}})
        for (auto at=alphabet;ld8(at);++at) if(ld8(at)!='#') {
            const auto s=std::string("#")+prefix+char(ld8(at))+'\0';
            for(unsigned scale:{0u,50u,99u,100u,101u,175u}) compare(s,0,scale,192);
        }
    std::ifstream cases(argv[2]); std::string key, hex;
    unsigned rows=0,tokens=0;
    while(cases>>key>>hex){
        const auto s=unhex(hex); ++rows; std::cout<<key;
        for (unsigned p=0;p+1<s.size() && s[p];){
            if (s[p]!='#'){check(static_cast<unsigned char>(s[p])>=0x80 || s.substr(p,2)=="CR","fixture grammar");p+=2;continue;}
            const auto n=compare(s,p,100,352);
            for(unsigned scale:{50u,75u,99u,101u,125u,175u,327u}) compare(s,p,scale,192);
            const auto metrics=*story::measure_alternate_font(story::parse_alternate_font(bytes(s),p),100,352);
            std::cout<<" @"<<p<<':'<<n<<'/'<<metrics.advance_fixed<<'/'<<metrics.columns;
            ++tokens; p+=n;
        }
        install(s); fresh(100,352);
        Cpu c{}; c.r[4].w[0]=object; call(c,0x132af0);
        const auto expected=std::find_if(extents.begin(),extents.end(),[&](const auto &extent){return extent.key==key;});
        check(expected!=extents.end() && ld16(object+170)==expected->width && ld16(object+172)==expected->height,
              "retail whole-string measured extent");
        std::cout<<" whole="<<ld16(object+170)<<'x'<<ld16(object+172)<<'\n';
    }
    check(rows==7 && tokens==10,"all exact source rows and commands");
    return 0;
}catch(const std::exception &e){std::cerr<<"LEGACY FONT: "<<e.what()<<'\n';return 1;}}
