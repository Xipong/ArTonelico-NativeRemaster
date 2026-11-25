#include "ps2/generated.hpp"
static void test_callee(ps2::Cpu &c,unsigned unit,unsigned entry) {
    // Texture/CLUT upload and the world lighting helper are already represented
    // by the saved GS state. Only the original writer and projection run here.
    if(!((unit==0x27&&entry==157)||(unit==3&&(entry==92||entry==205))))
        throw std::runtime_error("unexpected original writer callee "+std::to_string(unit)+":"+std::to_string(entry));
    c.pc=c.r[31].w[0];
}
namespace ps2 {
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(std::uint32_t){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&){std::abort();}
void slow_st128(std::uint32_t,const Reg128&){std::abort();}
bool preempt(Cpu&){throw std::runtime_error("unexpected writer preempt");}
void call(Cpu&,std::uint32_t,unsigned){throw std::runtime_error("unexpected indirect writer callee");}
}
using namespace ps2;
// ACTUAL WRITER
// ACTUAL ORIGINAL WRITER

int main(int argc,char **argv){try{
 check(argc==2);
 std::ifstream file(argv[1],std::ios::binary);
 file.read(reinterpret_cast<char*>(g_ram+0x992c78),32);
 file.read(reinterpret_cast<char*>(g_ram+0x4f56e0),20);
 file.read(reinterpret_cast<char*>(g_ram+0x4f4ffc),20);check(bool(file));
 constexpr unsigned display=0x1000000, bank=0x1010000, data=0x1020000, slot=0x1030000, sp=0x1f00000;
 constexpr auto tex0=0x2005800621312fc0ull;
 constexpr unsigned xs[]={34342,35391,34342,35391}, ys[]={32383,32383,34022,34022}, zs[]={3940,3940,3911,3911};
 auto seed=[&] {
    st32(display,bank);st32(display+4,bank);st32(display+48,0);
    st32(slot,0x4f56e0);st8(slot+32,1);st32(slot+36,data);
    for(unsigned i=0;i<4;++i){st32(data+12*i,std::bit_cast<unsigned>(xs[i]/16.f));
        st32(data+12*i+4,std::bit_cast<unsigned>(ys[i]/16.f));st32(data+12*i+8,std::bit_cast<unsigned>(float(zs[i])));}
    for(unsigned i=0;i<4;++i){st16(data+48+4*i,(i&1?137:96)*16);st16(data+50+4*i,(i&2?64:0)*16);}
    st16(data+64,2025);st8(data+67,0);st8(data+72,255);
    st32(0xa77cf8,0x3f800000);st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st32(0xa77cfc,std::bit_cast<unsigned>(640.f));st32(0xa77d00,std::bit_cast<unsigned>(448.f));
    for(unsigned i=0;i<4;++i)st32(0xc265d0+i*4,128);
    constexpr auto table=0xae0000-5408+2025*320;
    st32(table,0xffffffff);st16(table+16,0);st64(table+32,tex0);
    constexpr unsigned root=display+128;
    st32(root,display);
    Cpu c{};c.r[4].w[0]=root;c.r[5].w[0]=data;c.r[16].w[0]=slot;c.r[29].w[0]=sp;c.r[31].w[0]=0x15f7b0;
    c.budget=100000;c.vu0.vf[0].w[3]=0x3f800000;
    for(unsigned i=0;i<4;++i)c.vu0.vf[20+i].w[i]=0x3f800000;
    return c;
 };
 std::vector<atlas_dma::Cell> admitted;
 static auto *report=&admitted;
 atlas_dma::consumer=[](const gs::State &s,const gs::Vertex *v,int n,atlas_dma::Cell cell){
    report->push_back(cell);gs::gpu::draw(const_cast<gs::State&>(s),v,n);
 };
 auto original=seed();writer_original(original,15,0);check(ld32(display)==bank+176);
 std::array<std::uint8_t,176> bytes;std::memcpy(bytes.data(),g_ram+bank,176);
 auto expected=[](const gs::gpu::Triangle &t,unsigned i){check(t[0][0]==xs[i?1:0] && t[0][1]==ys[i?1:0]);
    check(t[2][0]==xs[i?3:2] && t[2][1]==ys[i?3:2]);
    check(t[2][3]==(i?2192u:1536u)&&t[2][4]==1024u);};
 for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<8;++variant){
    fresh(mode);atlas_dma::reset_epoch(); gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
    auto c=seed();
    if(variant==4)st32(0x4f56e0+12,51); // different material kind
    if(variant==5)gs::g_state.prmodecont=0; // matching packet, foreign effective state
    writer(c,15,0);
    check(c.pc==original.pc);check(std::memcmp(&original,&c,sizeof c)==0);
    check(std::memcmp(g_ram+bank,bytes.data(),176)==0);
    if(variant==4)st32(0x4f56e0+12,50);
    check(atlas_dma::used==((variant==4)?0u:1u));
    if(variant==1)st32(bank+160,ld32(bank+160)); // same-byte overwrite
    if(variant==2)atlas_dma::reset_epoch();
    if(variant==3)ps2::dma_fixture::g_ch[2].chcr=5; // chain DMA is not an authenticated normal submission
    if(variant==6){std::memcpy(g_ram+bank+176,g_ram+bank,176);} // identical unowned tag
    ps2::dma_fixture::deliver(2,bank,variant==6?22:11);
    if(variant==7)atlas_dma::reset_epoch(); // invalidate in-flight owner, not its bytes
    if(mode)std::memset(g_ram+bank,0xff,176); // queued packet owns original bytes
    flush();
    const unsigned accepted=(variant==0||variant==6||(variant==7&&!mode))?2:0;
    check(admitted.size()==accepted);
    check(gs::gpu::triangles.size()==(variant==6?4u:2u));
    if(variant!=5){expected(gs::gpu::triangles[0],0);expected(gs::gpu::triangles[1],1);}
    for(const auto &a:admitted)check(a.left==96&&a.right==136&&a.top==0&&a.bottom==63);
 }
 std::cout<<"PASS Qmap writer and both production GS kicks, 24 scenarios\n";
 return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
