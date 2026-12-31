// Pack-only probe or private stills through the production IPU registers
// and scheduled IDEC callback. No renderer or memory-card access.
#ifdef NDEBUG
#error Build this fixture with assertions enabled.
#endif
#include "at1_save_phase_art.hpp"
#include "ipu/ipu.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <utility>

namespace art=ps2::at1_save_phase_art;
namespace fs=std::filesystem;
using Bytes=std::vector<std::uint8_t>;
std::function<void()> scheduled;
Bytes output;

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
std::uint64_t frames_run(){return 0;}
std::uint64_t now(){return 0;}
std::uint64_t scheduled_at(int){return scheduled?1:UINT64_MAX;}
void schedule(int,std::uint64_t,std::function<void()> f){assert(!scheduled);scheduled=std::move(f);}
namespace dmac {
std::span<const std::uint8_t> ipu_pull(std::size_t){return {};}
std::size_t ipu_push_many(const std::uint8_t *p,std::size_t count) {
    output.insert(output.end(),p,p+16*count);return count;
}
}
namespace hw { void intc_raise(unsigned cause){assert(cause==8);} }
}
using namespace ps2;

Bytes decode(const fs::path &file,bool flat) {
    std::ifstream in(file,std::ios::binary);
    Bytes data{std::istreambuf_iterator<char>(in),{}};
    assert(data.size()>32 && !std::memcmp(data.data(),"ipum",4) &&
        art::u16(data.data()+8)==art::width && art::u16(data.data()+10)==art::height && art::u32(data.data()+12)==1);
    constexpr unsigned command=0x10002000;
    output.clear();
    ipu::reset();
    ipu::write32(command,0);
    if(flat) {
        std::array<std::uint8_t,16> q{};
        q.fill(16);
        for(unsigned i=0;i<4;++i)ipu::write_fifo(q.data());
        ipu::write32(command,0x50000000);
    }
    data.resize((data.size()+15)&~std::size_t(15));
    for(std::size_t i=16;i<data.size();i+=16)ipu::write_fifo(data.data()+i);
    ipu::write32(command,0x40000000);
    const unsigned flags=data[16];
    ipu::write32(command+16,(flags&~4u)<<16);
    ipu::write32(command,0x40000008);
    ipu::write32(command,0x10010000u|((flags&4u)<<22));
    assert(output.empty() && scheduled);
    auto fn=std::exchange(scheduled,{});
    fn();
    assert(output.size()==art::bytes && !(ipu::read32(command+4)&0x80000000u));
    return output;
}
Bytes row_major(const Bytes &frame) {
    Bytes result(frame.size());
    for(unsigned y=0;y<art::height;++y)for(unsigned x=0;x<art::width;++x)
        std::copy_n(&frame[art::offset(x,y)],4,&result[(y*art::width+x)*4]);
    return result;
}
void write(const fs::path &path,const Bytes &data) {
    assert(!fs::exists(path));
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),data.size());out.close();assert(out);
}
constexpr std::array<unsigned,6> xy{0,196,197,204,6501,6697};
static_assert(art::cw==197 && art::ch==34 && xy.back()==art::cw*art::ch-1);
void edit(Bytes &frame,unsigned phase) {
    for(const unsigned n:xy) {
        const auto at=art::offset(57+n%197,350+n/197);
        frame[at]^=std::uint8_t(1+phase);
        frame[at+2]^=0x40;
    }
}
int main(int argc,char** argv) {
    if(argc==2) {
        const auto pack=art::load(argv[1]);
        std::cout<<(!pack.valid?"invalid":pack.retail?"v2":"v1")<<'\n';
        return 0;
    }
    assert(argc==4);
    const fs::path assets=argv[1],path=argv[2];
    const std::string action=argv[3];
    const bool prepare=action=="prepare" || action=="export";
    const bool configured=!prepare && action!="stock";
    assert(os::set_env("PS2_AT1_SAVE_BG_LOCALE",configured?path.string():std::string{}));
    const auto pack=configured?art::load(path.string()):art::Package{};
    assert(pack.valid==(action=="v1" || action=="v2"));
    constexpr unsigned stack=0x100000,rgb=0x103dac0;
    Cpu cpu{};
    cpu.r[31].w[0]=0x134248;cpu.r[29].w[0]=stack;cpu.r[23].w[0]=rgb;
    st32(stack+80,0x134b98);st32(stack+104,0x134c94);st32(stack+128,0x30bfcc);
    st32(0xa7d628,640);st32(0xa7d62c,448);st32(0xa7d630,1);st32(0x58e058,rgb-0x6b640);
    for(unsigned i=0;i<3;++i) {
        const auto name="SAVE_BG"+std::to_string(i+1);
        const auto asset=assets/(name+".ipu");
        auto stock=decode(asset,false);
        if(action=="export") {
            write(path/(name+".rgba"),row_major(stock));
            continue;
        }
        auto flat=decode(asset,true);
        auto edited=stock;edit(edited,i);
        if(prepare) {
            const auto file=name+".rgba";
            write(path/"original"/file,row_major(stock));
            write(path/"edited"/file,row_major(edited));
            write(path/"flat"/file,row_major(flat));
            continue;
        }
        auto matches=[](const Bytes &image) {return !std::memcmp(ram_access_range(rgb,art::bytes),image.data(),art::bytes);};
        const auto put=[](const Bytes &image){copy_to_ram(rgb,image.data(),art::bytes);};
        st32(0xc3ee20,i+6);st32(0xc3ee24,i+6);
        put(stock);
        cpu.r[31].w[0]^=4;art::before_pack(cpu);assert(matches(stock));cpu.r[31].w[0]^=4;
        st32(stack+80,0);art::before_pack(cpu);assert(matches(stock));st32(stack+80,0x134b98);
        st32(0xc3ee24,1);art::before_pack(cpu);assert(matches(stock));st32(0xc3ee24,i+6);
        st32(0xc3ee20,0x10000+i+6);art::before_pack(cpu);assert(matches(stock));st32(0xc3ee20,i+6);
        st32(0x58e058,rgb-0x6b640+16);art::before_pack(cpu);assert(matches(stock));st32(0x58e058,rgb-0x6b640);
        const auto wrong=decode(assets/("SAVE_BG"+std::to_string((i+1)%3+1)+".ipu"),false);
        put(wrong);
        art::before_pack(cpu);assert(matches(wrong));
        for(unsigned at:{art::offset(639,447),art::offset(57,350)}) {
            auto damaged=stock;damaged[at]^=1;put(damaged);art::before_pack(cpu);assert(matches(damaged));
        }
        put(stock);art::before_pack(cpu);
        assert(matches(action=="v2"?edited:stock)); // all bytes, including alpha and outside ROI
        put(flat);art::before_pack(cpu);
        if(action=="v1") {
            // Exactly the same sorted RGB writes as V2, only the legacy
            // header and crop identities differ.
            for(unsigned n:xy) {
                const auto at=art::offset(57+n%197,350+n/197);
                std::copy_n(&edited[at],3,&flat[at]);
            }
        }
        assert(matches(flat));
        std::cout<<name<<" "<<action<<" verified (both matrix profiles, full RGBA)\n";
    }
}
