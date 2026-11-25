// Production draw, flush and submit owner, with a byte-exact reference leg.
#include "gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); extern std::uint32_t g_off16[64][64]; }
namespace ps2::gs::gpu { namespace {
using U=std::uint32_t;
using Sprite=std::array<Vertex,2>;
constexpr U bank=0x3740, copy_bank=0x3100, ctl=0x2500, poison=0xdbabc314;
void need(bool ok,const char *what) { if(!ok) throw std::runtime_error(what); }

State target(U bp=bank,U psm=PSMCT16,U bw=4,U height=256) {
    State s{}; s.prim=6; s.prmodecont=1; s.colclamp=1;
    auto &c=s.ctx[0];
    c.xyoffset=0x0000780000007800ull;
    c.scissor=(std::uint64_t(height-1)<<48)|(std::uint64_t(bw*64-1)<<16);
    c.frame=(bp/32)|(std::uint64_t(bw)<<16)|(std::uint64_t(psm)<<24);
    c.test=0x30000; c.zbuf=0x100000010ull;
    return s;
}
Sprite rect(U x,U y,U w,U h,U rgba=0) {
    Sprite v{};
    for(U i=0;i<2;++i) {
        auto &p=v[i]; p.x=0x7800+16*(x+i*w); p.y=0x7800+16*(y+i*h);
        p.r=rgba; p.g=rgba>>8; p.b=rgba>>16; p.a=rgba>>24; p.q=1;
    }
    return v;
}
void kick(const State &s,const Sprite &v) { ++g_setup_generation; draw(s,v.data(),2); }
void confirm(bool accepted,bool only=true) {
    flush_all();
    need(!g_commands.empty() && g_commands.back().pipeline==kRaster,"missing actual raster record");
    const auto &c=g_commands.back();
    need(bool(c.bank_clear)==accepted && (c.bank_clear.only_draw==(only&&accepted)),"bank-clear eligibility or cardinality");
    need(bool(g_param_records[c.param][18])==accepted,"compatibility prefix uniform");
}
void gs_copy(U from,U to) {
    State copy{};
    copy.bitbltbuf=from|(4ull<<16)|(2ull<<24)|(std::uint64_t(to)<<32)|(4ull<<48)|(2ull<<56);
    copy.trxreg=16|(16ull<<32);
    local_copy(copy);
}
void reference_records() {
    for(auto &c:g_commands) if(c.bank_clear) {
        c.bank_clear={}; g_param_records[c.param][18]=0;
    }
}
void save(const char *path,const std::vector<U> &data) {
    std::ofstream f(path,std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(U));
    f.close(); need(bool(f),"write final VRAM");
}
int run(const char *out,bool reference,const char *retained) {
    build_tables(); need(init(Mode::primary),"offscreen Vulkan GS init");
    auto info=WGPU_ADAPTER_INFO_INIT;
    need(wgpuAdapterGetInfo(g_adapter,&info)==WGPUStatus_Success && info.backendType==WGPUBackendType_Vulkan,"actual Vulkan adapter");
    std::cout<<"adapter="<<std::string(info.device.data,info.device.length)<<" scale="<<g_scale<<'\n';
    wgpuAdapterInfoFreeMembers(info);
    const U lanes=g_scale*g_scale;
    std::vector<U> raw(kMemorySize/4*lanes,poison);
    wgpuQueueWriteBuffer(g_queue,g_vram,0,raw.data(),raw.size()*sizeof(U));

    const auto full=rect(0,0,256,256);
    auto zero=target();
    kick(zero,full); confirm(true);
    gs_copy(bank,copy_bank); // A real subsequent consumer must see packed zero.
    auto blend=zero; blend.prim|=64; blend.ctx[0].alpha=0x44;
    kick(zero,full); kick(blend,rect(0,0,64,32,0x80f80000)); confirm(true,false);
    gs_copy(bank,copy_bank+0x20); // sees paint, not the clear or the initial word

    // Nearby legitimate behaviors retain the compatibility shader. Depth
    // writes and reads, aliasing texture, alpha, DATE and scanline mask cannot
    // become full storage overwrites. CT24 retains its poison upper byte.
    auto ctl_zero=target(ctl,PSMCT32,1,64);
    kick(ctl_zero,rect(0,32,64,32)); confirm(true);
    auto ct24=target(ctl+0x40,PSMCT24,1,64);
    kick(ct24,rect(0,0,64,64)); confirm(false);
    for (unsigned neg=0;neg<7;++neg) {
        auto bad=zero; auto r=full;
        auto &c=bad.ctx[0];
        switch(neg) {
            case 0: c.zbuf&=~(1ull<<32); break;
            case 1: c.test=0x50000; break;
            case 2: c.test|=1ull|2ull; c.fba=1; break;
            case 3: c.test|=1ull<<14; break;
            case 4: bad.scanmsk=2; c.frame|=0xff000000ull<<32; break;
            case 5: c.scissor-=1ull<<48; break;
            default: c.frame=(c.frame&~0x1ffull)|511u; break;
        }
        kick(bad,r); confirm(false);
    }
    auto feedback=zero; feedback.prim|=16|256;
    feedback.ctx[0].tex0=bank|(4ull<<14)|(2ull<<20)|(8ull<<26)|(8ull<<30);
    feedback.ctx[0].clamp=5; // one small clamped footprint stays in the original batch
    auto sample=rect(1,0,32,32,0x80808080);
    sample[1].u=sample[1].v=32*16;
    const auto before_alias=g_commands.size();
    kick(zero,full); kick(feedback,sample); confirm(false);
    need(g_commands.size()==before_alias+2 && g_commands[before_alias].pipeline==kSnapshot,
         "feedback kept one original raster with an earlier snapshot");

    // Authenticated source draws can be exercised without a game/window. The
    // runner supplies only exact compatible context/vertices from the stream.
    unsigned captured=0;
    if(retained) {
        std::ifstream f(retained,std::ios::binary);
        static_assert(sizeof(Context)==104 && sizeof(Sprite)==80);
        for(;f.read(reinterpret_cast<char*>(&zero.ctx[0]),sizeof(Context));++captured) {
            Sprite v{}; f.read(reinterpret_cast<char*>(v.data()),sizeof(v)); need(bool(f),"partial retained fixture");
            kick(zero,v); confirm(true);
        }
        need(captured==27 && f.eof(),"expected complete retained clear roster");
    }
    if(reference) reference_records();
    const auto before=g_dispatches[kRaster];
    submit(); need(wait_gpu(),"GPU completed all observers");
    const auto compatibility=g_dispatches[kRaster]-before;
    std::cout<<(reference?"reference":"native")<<" raster="<<compatibility<<" clears="<<g_native_bank_clears
             <<" raster_omitted="<<g_native_bank_raster_omitted<<" retained_clear_records="<<captured<<'\n';
    need(g_native_bank_clears==(reference?0:3+captured),"did not encode expected exact native fills");
    need(g_native_bank_raster_omitted==(reference?0:2+captured),"did not omit expected whole rasters");
    need(compatibility==(reference?12+captured:10),"unexpected physical compatibility dispatches");
    need(read_back(g_vram,raw.size()*4,raw.data()),"full physical VRAM readback");
    const auto p16=[&](U base,U x,U y,U sample) {
        const U off=base*256+g_off16[y][x];
        return (raw[(off/4)*lanes+sample]>>((off&2u)*8))&65535;
    };
    for(U k=0;k<lanes;++k) {
        need(!p16(copy_bank,0,0,k) && !p16(copy_bank,8,0,k),"first local-copy reader sees both cleared lanes");
        need(p16(copy_bank+0x20,0,0,k)==0xfc00u && p16(copy_bank+0x20,8,0,k)==0xfc00u,"later local-copy reader sees blended paint");
        need(raw[address32(ctl+0x40,1,0,0)/4*lanes+k]==0xdb000000u,"CT24 high byte survives");
        need(raw[address32(ctl,1,0,0)/4*lanes+k]==poison && !raw[address32(ctl,1,0,32)/4*lanes+k],"row interval does not clear a neighbor");
    }
    save(out,raw);
    return 0;
}
#include "native_cross_bank_wgpu.inc"
}}
int main(int argc,char **argv) try {
    if(argc==2 && std::string_view(argv[1])=="--cross-bank") {
        ps2::gs::gpu::cross_bank_copy();
        return 0;
    }
    if(argc!=3 && argc!=4) return 2;
    return ps2::gs::gpu::run(argv[1],std::string_view(argv[2])=="reference",argc==4?argv[3]:nullptr);
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
