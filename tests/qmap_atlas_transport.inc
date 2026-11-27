#include "ps2/generated.hpp"
#include "ps2/system.hpp"
static unsigned flush_helper_count=0,flush_yield=0,flush_dma_count=0;
static std::vector<std::pair<unsigned,unsigned>> flush_helpers;
static void test_callee(ps2::Cpu &c,unsigned unit,unsigned entry) {
    // Texture/CLUT upload and the world lighting helper are already represented
    // by the saved GS state. Only the original writer and projection run here.
    const bool flush=(unit==0x8f&&(entry==253||entry==132||entry==239)) ||
                     (unit==0x8b&&entry==123) || (unit==0x11&&entry==69) || (unit==0xe&&entry==163);
    if(!flush && !((unit==0x27&&entry==157)||(unit==3&&(entry==92||entry==108||entry==175||entry==205))))
        throw std::runtime_error("unexpected original writer callee "+std::to_string(unit)+":"+std::to_string(entry));
    c.pc=c.r[31].w[0];
    if(flush) {
        flush_helpers.emplace_back(unit,entry);++flush_helper_count;
        if(unit==0x8f&&entry==239)++flush_dma_count;
        if(flush_helper_count==flush_yield)c.pc=0xfeed0000;
    }
}
namespace ps2 {
Options g_options{};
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
void dispatch(Cpu&,std::uint32_t,unsigned){throw std::runtime_error("unexpected cached setup dispatch");}
}
using namespace ps2;
// ACTUAL WRITER
// ACTUAL ORIGINAL WRITER
// ACTUAL EMPTY FLUSHES
// ACTUAL CACHED SETUP

int main(int argc,char **argv){try{
 check(argc==2);
 std::ifstream file(argv[1],std::ios::binary);
 file.read(reinterpret_cast<char*>(g_ram+0x992c78),32);
 file.read(reinterpret_cast<char*>(g_ram+0x4f56e0),20);
 file.read(reinterpret_cast<char*>(g_ram+0x4f4ffc),20);
 file.read(reinterpret_cast<char*>(g_ram+0x992a80),48);check(bool(file));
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
 for(const auto kind:{50u,51u}) {
    auto c=seed();
    constexpr unsigned root=display+128;
    st32(root+656,1);st32(root+660,1);
    c.r[5].w[0]=kind;c.r[31].w[0]=0x15f758;
    std::memset(g_spr,0x75,kScratchpadSize);
    cached_setup(c,67,0);
    check(c.pc==0x15f758 && c.r[29].w[0]==sp);
    check(ld32(display)==bank && !ld32(display+48));
    check(ld32(root+656)==1 && ld32(root+660)==1);
    for(const auto b:g_spr)check(b==0x75);
 }
 std::cout<<"PASS real cached Qmap type-50/51 setup emits no mandatory GIF prefix\n";
 std::vector<atlas_dma::Cell> admitted;
 static auto *report=&admitted;
 atlas_dma::consumer=[](const gs::State &s,const gs::Vertex *v,int n,atlas_dma::Cell cell){
    report->push_back(cell);gs::gpu::draw(const_cast<gs::State&>(s),v,n);
 };
 auto original=seed();writer_original(original,15,0);check(ld32(display)==bank+176);
 std::array<std::uint8_t,176> bytes;std::memcpy(bytes.data(),g_ram+bank,176);
 auto expected=[&](const gs::gpu::Triangle &t,unsigned i){check(t[0][0]==xs[i?1:0] && t[0][1]==ys[i?1:0]);
    check(t[2][0]==xs[i?3:2] && t[2][1]==ys[i?3:2]);
    check(t[2][3]==(i?2192u:1536u)&&t[2][4]==1024u);};
 for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<8;++variant){
    fresh(mode);atlas_dma::reset_epoch(); gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
    ps2::dma_fixture::g_ch[2].chcr=1; // the chain-DMA refusal must not leak into the next case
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
 // The ordinary writer's cell receipt must survive both scratch banks
 // and all queue modes without a parallel metadata-only writer.
 for(unsigned mode=0;mode<3;++mode)for(unsigned bank_index=0;bank_index<2;++bank_index)
 for(unsigned variant:{0u,3u,4u,5u,6u}) {
    fresh(mode);atlas_dma::reset_epoch();
    gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
    const unsigned scratch=kScratchpadBase+bank_index*8192;
    auto c=seed();st32(display,scratch);st32(display+4,scratch);st32(display+64,bank_index);st32(display+100,0);
    writer(c,15,0);
    check(ld32(display)==scratch+176 && atlas_dma::scratch_cells::has_pending());
    if(variant<4)at1_qmap_atlas::arm(display,11);
    if(variant==5)at1_qmap_atlas::arm(display,12); // exact QWC is part of ownership
    if(variant==6) {
        // The original final flush may end without issuing DMA. Its terminal
        // hook must retire this completed packet even if the SPR bytes stay.
        st32(display,scratch);st32(display+48,0);
        Cpu tail{};tail.r[4].w[0]=display;tail.r[28].w[0]=0xa7ea70;
        tail.r[29].w[0]=sp;tail.r[31].w[0]=0x123456;tail.budget=100000;
        flush_dma_count=0;flush_native_0(tail,0x106a0c,0);
        check(!flush_dma_count && !atlas_dma::scratch_cells::has_pending());
        at1_qmap_atlas::arm(display,11);
    }
    if(variant==3)
        scratch_revision::written(bank_index*8192+160,16); // exact same bytes, stale cell ownership
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,0x80000000u+bank_index*8192,11);
    if(mode)std::memset(g_spr+bank_index*8192,0xff,176); // immutable queue copy
    flush();
    check(gs::gpu::triangles.size()==2);
    check(admitted.size()==(variant==0?2u:0u));
    for(const auto &cell:admitted)check(cell.left==96&&cell.right==136&&cell.top==0&&cell.bottom==63);
    check(!atlas_dma::scratch_cells::has_pending());
 }
 std::cout<<"PASS exact scratch atlas-cell claims through both banks/queues\n";
 // Every authenticated wide-only quad emits its original ordered packet.
 // resident/pending textures and CLUT, RAM/scratch packets and live half-texel
 // UVs, including a legitimate charge surplus.
 gs::authored_scene::wide_geometry_owner.store(true);
 for(unsigned mode=0;mode<3;++mode)for(bool left:{false,true})for(unsigned bank_index:{0u,1u})
 for(unsigned material:{0u,1u,2u})for(unsigned qwc:{0u,2u})
 for(bool ram:{false,true})for(bool adjust_uv:{false,true}) {
    g_options.widescreen=true;
    constexpr unsigned texture_row=0xadeae0+2025*320;
    const unsigned destination=ram?bank:kScratchpadBase+8192*bank_index;
    auto *packet=ram?g_ram+destination:g_spr+destination-kScratchpadBase;
    const unsigned charge=qwc?1u:0u;
    const int delta=left?-8500:4000;
    auto ordinary=[&](int dx) {
        std::memset(g_ram+texture_row,0,320);
        auto c=seed();st32(display,destination+qwc*16);st32(display+4,destination);st32(display+48,qwc+charge);
        st32(display+64,bank_index);st32(display+100,0);
        if(adjust_uv)st16(data+48,ld16(data+48)+8u);
        if(material!=0) {
            st16(texture_row+16,1);st64(texture_row+32,tex0);
            st32(texture_row,tex0&0x3fff);st32(texture_row+4,(tex0>>37)&0x3fff);
            st16(texture_row+304,1);st16(texture_row+306,material==1?1:2);
        }
        st32(0x58eba8,0);st8(0xd10de0+19,0);st8(0xd10de0+51,0);
        for(unsigned i=0;i<4;++i) {
            st32(data+12*i,std::bit_cast<unsigned>((int(xs[i])+dx)/16.f));
            st32(0xc265d0+4*i,128u);
        }
        std::memset(g_spr,0x75,kScratchpadSize);
        if(ram)std::memset(packet,0x75,atlas_dma::bank_bytes);
        if(qwc) {
            const std::array<std::uint64_t,4> prefix{0x1000000000008001,1,0x1234,0};
            std::memcpy(packet,prefix.data(),sizeof prefix);
        }
        return c;
    };
    fresh(mode);atlas_dma::reset_epoch();admitted.clear();
    auto center=ordinary(0);writer_original(center,15,0);
    const auto bytes_written=ld32(display)-destination;
    const auto charged=ld32(display+48);
    check(bytes_written>=176+16*qwc && bytes_written<=8192);
    gs::gpu::triangles.clear();
    gs::g_state.prmodecont=1;
    gif::render(3,packet,bytes_written/16);
    check(gs::gpu::triangles.size()==2);
    auto reference=gs::gpu::triangles;
    for(auto &triangle:reference)for(auto &v:triangle)v[0]=unsigned(int(v[0])+delta);

    auto rejected=ordinary(delta);writer_original(rejected,15,0);
    check(ld32(display)==destination+qwc*16 && ld32(display+48)==qwc+charge);
    fresh(mode);atlas_dma::reset_epoch();admitted.clear();
    gs::gpu::triangles.clear();gs::g_state.prmodecont=1;
    auto recovered=ordinary(delta);writer(recovered,15,0);
    check(ld32(display)==destination+bytes_written && ld32(display+48)==charged &&
          recovered.pc==center.pc);
    check(ld16(data+48)==96*16+8u*adjust_uv);
    at1_qmap_atlas::arm(display,bytes_written/16);
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,ram?destination:0x80000000u+destination-kScratchpadBase,bytes_written/16);
    flush();
    check(gs::gpu::triangles==reference);
 }
 std::cout<<"PASS production wide Qmap writer retains ordered source triangles in all queue and bank modes\n";
 // Compare original and production alternate empty flush continuations.
 using Flush=void(*)(Cpu &,unsigned,unsigned);
 const std::array<Flush,2> stock_flushes{flush_original_0,flush_original_1};
 const std::array<Flush,2> native_flushes{flush_native_0,flush_native_1};
 unsigned empty_cases=0;
 for(unsigned mode=0;mode<3;++mode)for(unsigned route=0;route<2;++route)
 for(unsigned bank_index=0;bank_index<2;++bank_index)
 for(unsigned stop=0;stop<=4;++stop) {
    fresh(mode);atlas_dma::reset_epoch();
    g_options.widescreen=true;
    constexpr unsigned texture_row=0xadeae0+2025*320;
    const unsigned scratch=kScratchpadBase+bank_index*8192;
    auto c=seed();
    st32(display,scratch);st32(display+4,scratch);st32(display+48,0);
    st32(display+64,bank_index);st32(display+100,0);
    std::memset(g_spr,0x75,kScratchpadSize);
    c={};c.r[4].w[0]=display;c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=sp;
    c.r[31].w[0]=0x123456;c.budget=100000;
    const auto initial=c;
    std::array<std::uint8_t,104> initial_display;
    std::copy_n(g_ram+display,initial_display.size(),initial_display.begin());
    std::array<std::uint8_t,32> initial_stack;
    std::copy_n(g_ram+sp-32,initial_stack.size(),initial_stack.begin());
    constexpr unsigned timer=0xa7ea70-32392;
    st32(timer,0);
    const auto run=[&](Flush f) {
        Cpu current=initial;flush_helper_count=flush_dma_count=0;flush_yield=stop;flush_helpers.clear();
        std::copy(initial_display.begin(),initial_display.end(),g_ram+display);
        std::copy(initial_stack.begin(),initial_stack.end(),g_ram+sp-32);
        unsigned entry=route?0x106b6c:0x106a0c;
        for(unsigned resumes=0;resumes<3;++resumes) {
            f(current,entry,0);
            if(current.pc!=0xfeed0000)break;
            entry=current.r[31].w[0];flush_yield=0;
            if(entry==0x106a98)break; // the next frame operation is outside this exact slice
        }
        return current;
    };
    auto original=run(stock_flushes[route]);
    std::array<std::uint8_t,104> stock_display;
    std::copy_n(g_ram+display,stock_display.size(),stock_display.begin());
    std::array<std::uint8_t,32> stock_stack;
    std::copy_n(g_ram+sp-32,stock_stack.size(),stock_stack.begin());
    const auto stock_helpers=flush_helpers;
    check(!flush_dma_count);
    auto observed=run(native_flushes[route]);
    check(!std::memcmp(&original,&observed,sizeof observed));
    check(!std::memcmp(g_ram+display,stock_display.data(),stock_display.size()));
    check(!std::memcmp(g_ram+sp-32,stock_stack.data(),stock_stack.size()));
    check(flush_helpers==stock_helpers && !flush_dma_count && !atlas_dma::scratch_cells::has_pending());
    for(const auto b:g_spr)check(b==0x75);
    flush();
 }
 std::cout<<"PASS "<<empty_cases<<" ordinary empty-tail final flushes; identical CPU/RAM/SDK trace\n";
 return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

