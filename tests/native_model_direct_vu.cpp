#include "native_model_direct_fixture.hpp"
#include "ps2/vu_ops.hpp"

using namespace direct_fixture;
namespace {
alignas(16) std::array<std::uint8_t,16384> memory;
ordered::Packet emitted;
constexpr unsigned input=128, output=512;
unsigned kicks{};
}
namespace ps2::vu {
std::uint32_t top() { return input; }
void interpret(int,std::uint32_t) { throw std::runtime_error("unexpected VU control-flow fallback"); }
void kick(int unit,std::uint32_t address) {
    check(unit==1 && address==output,"retail VU output ownership");
    Words header; std::memcpy(header.data(),memory.data()+16*(address+3),16);
    const auto size=16*(4+3*(header[0]&32767));
    check(size<4096 && 16*address+size<=memory.size(),"retail VU output extent");
    emitted={1,{memory.begin()+16*address,memory.begin()+16*address+size}};
    ++kicks;
}
}
namespace gen {
void vu1_172364F86D5A30DC(ps2::Vu0Regs &,std::uint8_t *);
void vu1_D47DFEDC2E725057(ps2::Vu0Regs &,std::uint8_t *);
}

ordered::Packet retail(const direct::Shape &source,const Matrix &c,const Matrix &w,const Words &g) {
    memory.fill(0); emitted={}; kicks=0;
    const auto store=[](unsigned q,Words words) { std::memcpy(memory.data()+16*q,words.data(),16); };
    std::memcpy(memory.data(),w.data(),64); std::memcpy(memory.data()+16*16,c.data(),64);
    store(8,{1,0x20000000,0xee,0}); store(9,{0,0x30000000,0x412,0});
    store(10,{output-input,0,0,0}); store(29,{0,0,0x40,0}); store(30,g);
    store(input,{std::uint32_t(source.corners.size())|0x8000,3,0,0}); store(input+1,{8,0,0,0});
    for (unsigned i=0;i<source.corners.size();++i) {
        store(input+2+i*4,source.corners[i].position);
        store(input+2+i*4+2,words(0,0,1,0));
        store(input+2+i*4+3,source.corners[i].color);
    }
    ps2::Vu0Regs r{}; r.vf[0].w[3]=ps2::fp::kOne;
    gen::vu1_172364F86D5A30DC(r,memory.data());
    check(r.tpc==0xb8,"retail VU matrix return");
    gen::vu1_D47DFEDC2E725057(r,memory.data());
    check(kicks==1 && r.tpc==0x608,"retail VU mesh return/kick");
    return emitted;
}

#ifndef AT1_NATIVE_MODEL_VU_LIBRARY
int main() {
    try {
        unsigned checked=0;
        for (unsigned i=0;i<160;++i) {
            auto c=camera(),w=identity();
            // Nontrivial source matrix multiplication, divide and subpixel
            // conversion. Z remains constant per triangle but not per pose.
            const float scale=0.8f+(i%13)*0.03125f;
            c[0]=words(scale,0.0125f*(i%7),0,0);
            c[1]=words(-0.0125f*(i%7),scale,0,0);
            c[3]=words(2048,2048,30000.f+float(i),1.f+float(i%5)*0.0009765625f);
            w[0]=words(0.75f,0.125f,0,0);
            w[1]=words(-0.125f,1.25f,0,0);
            w[3]=words(float(int(i)-80)*0.125f,-3.1875f,0,1);
            auto d=direct::build(shape(),c,w,guard(),0x40,9);
            check(bool(d),"source test pose refused");
            std::vector<ordered::Packet> p{control(0),retail(shape(),c,w,guard()),control(1)};
            if (!ordered::verify(p,*d)) {
                const auto &bytes=p[1].bytes;
                for (unsigned n=0;n<6;++n) {
                    Words a; std::memcpy(a.data(),bytes.data()+16*(6+3*n),16);
                    const auto &b=d->vertices[n];
                    std::cerr<<"pose "<<i<<" corner "<<n<<" source "<<a[0]<<' '<<a[1]<<' '<<(a[2]>>4)<<' '<<a[3]
                             <<" native "<<b.x16<<' '<<b.y16<<' '<<b.z<<'\n';
                }
                throw std::runtime_error("pinned VU/native geometry differs");
            }
            checked+=unsigned(d->vertices.size());
            // The same original kick must fail if the native world pose is
            // stale. This prevents accidentally validating an unused kernel.
            auto stale=w; stale[3][0]=std::bit_cast<std::uint32_t>(40.f);
            auto other=direct::build(shape(),c,stale,guard(),0x40,9);
            check(other && !ordered::verify(p,*other),"stale native pose accepted");
        }
        // Bank8 forwards authored vertex color, including VFT0I0 truncation.
        auto colored=shape();
        for (auto &v:colored.corners) v.color=words(53.875f,219.5f,0.75f,128.25f);
        auto d=direct::build(colored,camera(),identity(),guard(),0x40,9);
        check(bool(d),"truncated byte colors refused");
        std::vector<ordered::Packet> p{control(0),retail(colored,camera(),identity(),guard()),control(1)};
        check(ordered::verify(p,*d),"retail color truncation mismatch");
        auto outside=identity(); outside[3]=words(3000,0,0,1);
        auto old=retail(shape(),camera(),outside,guard());
        check(!direct::build(shape(),camera(),outside,guard(),0x40,9),"source ADC cut replaced by native clipping");
        bool adc=false;
        for (unsigned i=0;i<6;++i) adc|=(old.bytes[16*(6+3*i)+13]&128)!=0;
        check(adc,"guardband negative control did not reach source ADC");
        std::cout<<"bank8 pinned ELF VU: "<<checked+6<<" exact XY16/Z24/RGBA witnesses, source ADC and stale-pose negatives OK\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}

#endif
