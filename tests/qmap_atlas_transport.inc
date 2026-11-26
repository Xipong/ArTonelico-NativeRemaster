#include "ps2/generated.hpp"
#include "ps2/system.hpp"
static void test_callee(ps2::Cpu &c,unsigned unit,unsigned entry) {
    // Texture/CLUT upload and the world lighting helper are already represented
    // by the saved GS state. Only the original writer and projection run here.
    if(!((unit==0x27&&entry==157)||(unit==3&&(entry==92||entry==205))))
        throw std::runtime_error("unexpected original writer callee "+std::to_string(unit)+":"+std::to_string(entry));
    c.pc=c.r[31].w[0];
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
 // Exercise both original rejection branches with the bound producer. The
 // original writer and the instrumented writer must leave identical guest state.
 atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){};
 for (bool wide : {false,true}) for (bool left : {false,true})
 for (const unsigned rgba : {0x80808080u,0x6090c040u,0x20ff0080u})
 for (const unsigned qwc : {0u,4u}) for (unsigned lighting : {0u,1u,2u}) {
    g_options.widescreen=wide;
    constexpr unsigned texture_row=0xadeae0+2025*320;
    const unsigned scratch=kScratchpadBase+unsigned(!left)*8192;
    const int delta=left?-8500:4000;
    auto side_seed=[&] {
        auto c=seed();
        for (unsigned i=0;i<4;++i) st32(0xc265d0+4*i,(rgba>>(8*i))&255u);
        st32(display,scratch+qwc*16);st32(display+4,scratch);st32(display+48,qwc);
        st32(display+64,unsigned(!left));st32(display+100,0);
        st16(texture_row+16,1);st64(texture_row+32,0x20058a0621b11000ull);
        st8(data+69,0x21);st8(data+70,0x32);st8(data+71,0x43);st8(data+72,119);
        st8(data+73,0x50);st8(data+74,0x60);st8(data+75,0x70);st8(data+76,17);
        constexpr unsigned reference=0x1040000, lights=0xd10de0;
        st32(0xd10dd0,reference);
        for(unsigned axis=0;axis<3;++axis) {
            st32(reference+64+4*axis,0);st32(lights+4*axis,0);st32(lights+32+4*axis,0);
        }
        st8(lights+19,lighting==1);st8(lights+51,lighting==2);
        st8(lights+18,10);st8(lights+50,10);st8(lights+16,80);st8(lights+48,96);
        st32(0x58eba8,lighting==2 ? 0x13584c : 0);
        for (unsigned i=0;i<4;++i)
            st32(data+12*i,std::bit_cast<unsigned>((int(xs[i])+delta)/16.f));
        return c;
    };
    const auto fill=std::uint8_t{0xa5};
    std::memset(g_spr,fill,kScratchpadSize);
    auto expected=side_seed();writer_original(expected,15,0);
    auto observed=side_seed();atlas_dma::sides::discard();writer(observed,15,0);
    check(std::memcmp(&expected,&observed,sizeof observed)==0);
    check(ld32(display)==scratch+qwc*16 && ld32(display+48)==qwc);
    for (const auto b:g_spr) check(b==fill);
    check(atlas_dma::sides::pending.count==unsigned(wide));
    if (wide) {
        const auto &q=atlas_dma::sides::pending.quads[0];
        const unsigned fog_color=lighting==0 ? 0x433221 : lighting==1 ? 0x706050 : 0x8f9faf;
        const unsigned fog=lighting==0 ? 119 : lighting==1 ? 80 : 96;
        check(q.offset==qwc*16 && q.fog_color==fog_color && q.fog==fog && q.rgba==rgba);
        check(ld8(data+76)==17); // native evaluation never runs the mutating light writer
        for (unsigned i=0;i<4;++i) {
            check(q.strip[i].x16==unsigned(int(xs[i])+delta));
            check(q.strip[i].y16==ys[i] && q.strip[i].z==zs[i]);
        }
    }
 }
 g_options.widescreen=false;
 st32(0x58eba8,0);st8(0xd10de0+19,0);st8(0xd10de0+51,0);
 atlas_dma::sides::discard();
 // Two original tags. Three native side-quads share the frontier of the
 // second, and none may enter the delayed payload or original GS register tape.
 const std::array<std::uint64_t,8> stream{0x1000000000008001,1,0x1234,0,
                                          0x1000000000008001,1,0x5678,0};
 atlas_dma::side_consumer=[](const gs::State &state,std::span<const atlas_dma::SideQuad> q){
    check(q.size()==3 && q[0].strip[0].x16==1 && q[1].strip[0].x16==2 && q[2].strip[0].x16==3);
    gs::native_positions.push_back(state.rgbaq&255u);
 };
 for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<5;++variant){
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();
    const unsigned bank_offset=(mode&1)*8192;
    std::memcpy(g_spr+bank_offset,stream.data(),sizeof stream);
    for(unsigned j=0;j<3;++j){
        atlas_dma::SideQuad q{};q.strip[0].x16=j+1;
        q.offset=variant==1?16:variant==4?64:32;
        atlas_dma::sides::stage(display,0x70000000u+bank_offset,q);
    }
    if(variant==2)scratch_revision::written(bank_offset+24,8); // revoked without changing bytes
    atlas_dma::sides::arm(display,0x70000000u+bank_offset,4);
    check(atlas_dma::sides::armed());
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,0x80000000u+bank_offset,4);
    if(variant==3 && mode)atlas_dma::reset_epoch();
    if(mode)std::memset(g_spr+bank_offset,0xff,sizeof stream);
    flush();
    check((gs::g_state.rgbaq&255u)==0x78u); // both original tags ran
    const std::vector<std::size_t> positions=variant==4?std::vector<std::size_t>{0x78}:
        (variant==0 || (variant==3 && !mode))?std::vector<std::size_t>{0x34}:std::vector<std::size_t>{};
    if(gs::native_positions!=positions) throw std::runtime_error("Qmap side callback order: mode="+
        std::to_string(mode)+" variant="+std::to_string(variant)+" calls="+std::to_string(gs::native_positions.size()));
 }
 std::cout<<"PASS Qmap original writer and native side order through DMA, GIF and both queues\n";
 return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
