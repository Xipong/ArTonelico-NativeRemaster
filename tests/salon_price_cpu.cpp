#include "ui/text/internal.hpp"
#include "fixtures/ee_ram_only.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <string>
using namespace ps2;
namespace detail=ps2::at1_ui_text::detail;
namespace ps2::at1_ui_text::detail {
State state;
bool span(std::uint32_t a,std::size_t n){return a>=0x100000 && n<=kRamSize && a<=kRamSize-n;}
bool equal(std::uint32_t a,std::span<const std::uint8_t> b) {
    return span(a,b.size()) && std::equal(b.begin(),b.end(),g_ram+a);
}
std::size_t find_source(std::uint32_t a) {
    for(std::size_t i=0;i<state.targets.size();++i)if(state.targets[i].source==a)return i;
    return state.targets.size();
}
}
int main(int argc,char **argv) {
    assert(argc==2);
    std::ifstream in(argv[1],std::ios::binary);
    const detail::Bytes elf((std::istreambuf_iterator<char>(in)),{});
    assert(elf.size()>0x940000 && elf.size()<kRamSize-0xff000);
    std::copy(elf.begin(),elf.end(),g_ram+0xff000);
    constexpr unsigned formats[]={0xa3de00,0xa3dfd0,0xa3e1c8,0xa3e3d0};
    constexpr unsigned owner=0x1900000,sp=0x1e00000,dest=0x897670;
    const detail::Bytes num{0x82,0x50,0x82,0x51,0x82,0x52,0},ru_format{0x84,0x40,' ','%','s',0};
    auto &state=detail::state;state.proportional=true;state.mode=at1_text::Mode::present;
    for(auto fmt:formats){
        detail::Target t;t.source=fmt;t.format=1;t.target=ru_format;
        const auto *s=g_ram+fmt;t.original.assign(s,s+std::strlen(reinterpret_cast<const char*>(s))+1);
        state.targets.push_back(t);
    }
    const auto expand=[&](const detail::Bytes &fmt) {
        const auto fmt_string=std::string(fmt.begin(),fmt.end());
        const auto at=fmt_string.find("%s");assert(at!=std::string::npos);
        auto result=fmt;result.erase(result.begin()+at,result.begin()+at+2);
        result.insert(result.begin()+at,num.begin(),num.end()-1);return result;
    };
    for(unsigned k=0;k<4;++k)for(unsigned fault=0;fault<7;++fault){
        Cpu c{};c.r[18].d[0]=owner;c.r[29].d[0]=sp;c.r[28].d[0]=0xa7ea70;st16(owner+0x878,k);
        c.r[31].d[0]=0x2df5dc;c.r[4].d[0]=sp;c.r[5].d[0]=fault==1?124:123;
        detail::salon_price_observe(c,0x2df5d4);
        std::copy(num.begin(),num.end(),g_ram+sp);
        c.r[31].d[0]=0x2df608;c.r[4].d[0]=dest;c.r[5].d[0]=formats[(k+(fault==2))%4];c.r[6].d[0]=sp;
        detail::salon_price_observe(c,0x2df600);
        const auto stock=expand(state.targets[k].original);
        std::copy(stock.begin(),stock.end(),g_ram+dest);
        if(fault==3)g_ram[dest]^=1;
        c.r[31].d[0]=0x2df6d0;c.r[5].d[0]=1;c.r[10].d[0]=1;
        detail::salon_price_observe(c,0x2df6c8);
        if(fault==4)detail::salon_price_observe(c,0x2df6d0);
        const auto frame=sp-128,slot=detail::copy_base;
        c.r[29].d[0]=frame;c.r[31].d[0]=0x13f2e8;c.r[17].d[0]=slot;c.r[16].d[0]=slot+244;
        st16(slot,0);st64(frame+48,fault==5?owner+4:owner);st64(frame+104,0x13f3d8);st64(frame+112,0x2df6d0);
        if(fault==6)g_ram[dest]^=1;
        detail::Bytes jp,ru;
        const auto row=detail::take_salon_price(c,dest,jp,ru);
        if(!fault){assert(row==k && jp==stock && ru==expand(ru_format));assert(detail::equal(dest,stock));}
        else assert(row==state.targets.size() && jp.empty() && ru.empty());
    }
}
