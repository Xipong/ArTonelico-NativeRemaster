#include "ps2/generated.hpp"
#include "ps2/system.hpp"
static unsigned flush_helper_count=0,flush_yield=0,flush_dma_count=0;
static bool emulate_palette_upload=false;
static std::vector<std::pair<unsigned,unsigned>> flush_helpers;
static void test_callee(ps2::Cpu &c,unsigned unit,unsigned entry) {
    // Texture/CLUT upload and the world lighting helper are already represented
    // by the saved GS state. Only the original writer and projection run here.
    const bool flush=(unit==0x8f&&(entry==253||entry==132||entry==239)) ||
                     (unit==0x8b&&entry==123) || (unit==0x11&&entry==69) || (unit==0xe&&entry==163);
    if(!flush && !((unit==0x27&&entry==157)||(unit==3&&(entry==92||entry==108||entry==175||entry==205))))
        throw std::runtime_error("unexpected original writer callee "+std::to_string(unit)+":"+std::to_string(entry));
    if(unit==3 && entry==108 && emulate_palette_upload) {
        // The real palette uploader submits a separate GIF DMA when the
        // source bank is empty. Use a distinguishable GS write as the
        // observation of that upload, not a fake side-only callback.
        const std::array<std::uint64_t,4> change{0x1000000000008001,0xe,0x102030c9,1};
        ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(change.data()),2);
    }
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
// Diagnostic transport probe only. The production writer uses route_side,
// which never suppresses a visible source quad in favor of this metadata.
static bool fixture_side_metadata(const Cpu &cpu,bool wide) {
    if(!atlas_dma::side_consumer || g_watch_on)return false;
    const auto g=at1_qmap_atlas::field_side::geometry(cpu,wide);
    if(!g)return false;
    const auto capture=at1_qmap_atlas::field_side::capture(cpu,*g);
    return !(capture && capture->material_ready &&
             atlas_dma::sides::stage(capture->display,capture->bank,capture->quad));
}
// ACTUAL WRITER
// PRIVATE TRANSPORT PROBE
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
 // The same ordinary writer also runs in the physical scratch banks.
 // Its cell receipt and a side record must coexist in one GIF envelope.
 static unsigned side_calls=0;
 atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad> q){
    check(q.size()==1 && q.front().offset==0);++side_calls;
 };
 for(unsigned mode=0;mode<3;++mode)for(unsigned bank_index=0;bank_index<2;++bank_index)
 for(unsigned variant=0;variant<7;++variant) {
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();
    gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();side_calls=0;
    const unsigned scratch=kScratchpadBase+bank_index*8192;
    auto c=seed();st32(display,scratch);st32(display+4,scratch);st32(display+64,bank_index);st32(display+100,0);
    writer(c,15,0);
    check(ld32(display)==scratch+176 && atlas_dma::scratch_cells::has_pending());
    if(variant==1 || variant==2) {
        atlas_dma::SideQuad side{};
        atlas_dma::sides::stage(display,scratch,side);
    }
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
    if(variant==2 || variant==3)
        scratch_revision::written(bank_index*8192+160,16); // exact same bytes, stale cell ownership
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,0x80000000u+bank_index*8192,11);
    if(mode)std::memset(g_spr+bank_index*8192,0xff,176); // immutable queue copy
    flush();
    check(gs::gpu::triangles.size()==2);
    check(admitted.size()==(variant<2?2u:0u));
    check(side_calls==((variant==1 || variant==2)?1u:0u));
    for(const auto &cell:admitted)check(cell.left==96&&cell.right==136&&cell.top==0&&cell.bottom==63);
    check(!atlas_dma::scratch_cells::has_pending());
 }
 std::cout<<"PASS exact scratch atlas-cell claims and mixed side metadata through both banks/queues\n";
 // Independent diagnostic of the private metadata transport: prove the
 // side receipt captures the same pre-rejection source as the old culling
 // branch. The production writer is separately exercised afterwards.
 atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){};
 for (bool wide : {false,true}) for (bool left : {false,true})
 for (const unsigned rgba : {0x80808080u,0x6090c040u,0x20ff0080u})
 for (const unsigned qwc : {0u,4u}) for (unsigned charge_pad : {0u,1u}) for (unsigned lighting : {0u,1u,2u}) {
    if(!qwc && charge_pad)continue;
    g_options.widescreen=wide;
    constexpr unsigned texture_row=0xadeae0+2025*320;
    const unsigned scratch=kScratchpadBase+unsigned(!left)*8192;
    const int delta=left?-8500:4000;
    auto side_seed=[&] {
        auto c=seed();
        for (unsigned i=0;i<4;++i) st32(0xc265d0+4*i,(rgba>>(8*i))&255u);
        st32(display,scratch+qwc*16);st32(display+4,scratch);st32(display+48,qwc+charge_pad);
        st32(display+64,unsigned(!left));st32(display+100,0);
        st16(texture_row+16,1);st64(texture_row+32,0x20058a0621b11000ull);
        st32(texture_row,0x1000);st32(texture_row+4,unsigned((0x20058a0621b11000ull>>37)&0x3fff));
        st16(texture_row+304,1);st16(texture_row+306,1);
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
    auto observed=side_seed();atlas_dma::sides::discard();writer_metadata_probe(observed,15,0);
    check(std::memcmp(&expected,&observed,sizeof observed)==0);
    check(ld32(display)==scratch+qwc*16 && ld32(display+48)==qwc+charge_pad);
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
 // Real production route: every authenticated wide-only quad emits its
 // original ordered packet. A private painter that refuses its work cannot
 // cause the source geometry to disappear. Exercise both sides and banks,
 // resident/pending textures and CLUT, RAM/scratch packets and live half-texel
 // UVs, including a legitimate charge surplus.
 static unsigned private_calls=0;
 gs::authored_scene::wide_geometry_owner.store(true);
 atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){++private_calls;};
 atlas_dma::side_only_publisher=[](std::uint64_t,std::span<const atlas_dma::SideQuad>){return false;};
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
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();private_calls=0;admitted.clear();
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
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();private_calls=0;admitted.clear();
    gs::gpu::triangles.clear();gs::g_state.prmodecont=1;
    auto recovered=ordinary(delta);writer(recovered,15,0);
    check(ld32(display)==destination+bytes_written && ld32(display+48)==charged &&
          !atlas_dma::sides::pending.count && recovered.pc==center.pc);
    check(ld16(data+48)==96*16+8u*adjust_uv);
    at1_qmap_atlas::arm(display,bytes_written/16);
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,ram?destination:0x80000000u+destination-kScratchpadBase,bytes_written/16);
    flush();
    check(!private_calls && gs::gpu::triangles==reference);
 }
 std::cout<<"PASS production wide Qmap writer retains ordered source triangles, independent of private transport acceptance\n";
 // A resident side-only quad A has no guest packet yet. When the next
 // real writer B sees a changed CLUT generation, it takes the stock upload
 // branch. A must observe the earlier material state in all queue modes.
 static std::vector<unsigned> upload_order;
 atlas_dma::side_consumer=[](const gs::State &s,std::span<const atlas_dma::SideQuad> q){
    check(q.size()==1 && !q[0].offset);upload_order.push_back(s.rgbaq&255);
 };
 for(unsigned mode=0;mode<3;++mode) {
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();upload_order.clear();
    atlas_dma::side_only_publisher=gif::publish_side_only;
    g_options.widescreen=true;
    constexpr unsigned texture_row=0xadeae0+2025*320, scratch=kScratchpadBase;
    auto source_quad=[&](unsigned generation) {
        auto c=seed();st32(display,scratch);st32(display+4,scratch);st32(display+48,0);
        st32(display+64,0);st32(display+100,0);
        st16(texture_row+16,1);st64(texture_row+32,tex0);
        st32(texture_row,tex0&0x3fff);st32(texture_row+4,(tex0>>37)&0x3fff);
        st16(texture_row+304,1);st16(texture_row+306,generation);
        st32(0x58eba8,0);st8(0xd10de0+19,0);st8(0xd10de0+51,0);
        for(unsigned i=0;i<4;++i)st32(data+12*i,std::bit_cast<unsigned>((int(xs[i])+4000)/16.f));
        return c;
    };
    gs::g_state.rgbaq=0x69;
    auto a=source_quad(1);writer_metadata_probe(a,15,0);
    check(atlas_dma::sides::pending.count==1 && !ld32(display+48));
    auto b=source_quad(2);emulate_palette_upload=true;writer_metadata_probe(b,15,0);emulate_palette_upload=false;
    check(ld32(display+48)==11 && !atlas_dma::sides::pending.count);
    at1_qmap_atlas::arm(display,11);
    flush();
    check(upload_order==std::vector<unsigned>{0x69} && (gs::g_state.rgbaq&255)==0xc9);
 }
 std::cout<<"PASS empty scratch side order before stock palette upload\n";
 // An entirely classic-culled final tail has no GIF tag at all. Execute both
 // real final-flush callers, including every SDK wait and the zero-count
 // branch, after the real projected writer above has retained its geometry.
 // The old CPU/RAM/call trace remains exact; only an ordered native side list
 // is added. The controlled renderer boundary observes metadata, not pixels.
 std::vector<atlas_dma::SideQuad> empty_received;
 static auto *empty_report=&empty_received;
 atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad> q){
    empty_report->insert(empty_report->end(),q.begin(),q.end());
 };
 using Flush=void(*)(Cpu &,unsigned,unsigned);
 const std::array<Flush,2> stock_flushes{flush_original_0,flush_original_1};
 const std::array<Flush,2> native_flushes{flush_native_0,flush_native_1};
 unsigned empty_cases=0;
 for(unsigned mode=0;mode<3;++mode)for(unsigned route=0;route<2;++route)
 for(unsigned bank_index=0;bank_index<2;++bank_index)for(bool left:{false,true})
 for(unsigned stop=0;stop<=4;++stop)for(unsigned variant=0;variant<5;++variant) {
    if(variant==4 && (!stop || stop==4))continue;
    ++empty_cases;
    fresh(mode);atlas_dma::reset_epoch();atlas_dma::sides::discard();empty_received.clear();
    atlas_dma::side_only_publisher=gif::publish_side_only;
    g_options.widescreen=true;
    constexpr unsigned texture_row=0xadeae0+2025*320;
    const unsigned scratch=kScratchpadBase+bank_index*8192;
    auto c=seed();
    st32(display,scratch);st32(display+4,scratch);st32(display+48,0);
    st32(display+64,bank_index);st32(display+100,0);
    st16(texture_row+16,1);st64(texture_row+32,0x20058a0621b11000ull);
    st32(texture_row,0x1000);st32(texture_row+4,unsigned((0x20058a0621b11000ull>>37)&0x3fff));
    st16(texture_row+304,1);st16(texture_row+306,1);
    for(unsigned i=0;i<4;++i) {
        st32(data+12*i,std::bit_cast<unsigned>((int(xs[i])+(left?-8500:4000))/16.f));
        st32(0xc265d0+4*i,(0x4090c0d0u>>(8*i))&255u);
    }
    std::memset(g_spr,0x75,kScratchpadSize);
    writer_metadata_probe(c,15,0);
    check(atlas_dma::sides::pending.count==1 && atlas_dma::sides::pending.quads[0].offset==0);
    check(ld32(display)==scratch && ld32(display+48)==0);
    for(const auto b:g_spr)check(b==0x75);
    const auto expected_quad=atlas_dma::sides::pending.quads[0];
    const auto source_pending=atlas_dma::sides::pending;
    check(source_pending.empty_frontier);
    atlas_dma::sides::discard();
    if(variant==1)g_options.widescreen=false;
    if(variant==2)st32(display+100,0xffffffffu);
    if(variant==3)st32(display,scratch+16); // no longer a coherent empty bank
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
            if(variant==4) {
                // A real foreign EE GIF state command while the source task
                // is suspended invalidates only its native-only receipt.
                const std::array<std::uint64_t,4> foreign{0x1000000000008001,0xe,0x80706050,1};
                gif::transfer(3,reinterpret_cast<const std::uint8_t*>(foreign.data()),2);
            }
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
    check(!flush_dma_count && empty_received.empty());
    flush(); // settle the original branch's controlled foreign command too
    atlas_dma::sides::pending=source_pending; // exact producer-state fork for the native branch
    const auto gs_before=gs::g_state;
    auto observed=run(native_flushes[route]);
    check(!std::memcmp(&original,&observed,sizeof observed));
    check(!std::memcmp(g_ram+display,stock_display.data(),stock_display.size()));
    check(!std::memcmp(g_ram+sp-32,stock_stack.data(),stock_stack.size()));
    check(flush_helpers==stock_helpers && !flush_dma_count && !atlas_dma::sides::pending.count);
    for(const auto b:g_spr)check(b==0x75);
    flush();
    check(!std::memcmp(&gs_before,&gs::g_state,sizeof gs_before));
    if(empty_received.size()!=unsigned(variant==0))
        throw std::runtime_error("empty final Qmap tail missing/replayed at route="+std::to_string(route)+
            " queue="+std::to_string(mode)+" bank="+std::to_string(bank_index)+" variant="+std::to_string(variant));
    if(variant==0) {
        const auto &q=empty_received[0];
        check(!std::memcmp(q.strip.data(),expected_quad.strip.data(),sizeof q.strip) &&
              q.tex0==expected_quad.tex0 && q.offset==0);
        check(q.rgba==0x4090c0d0u && q.fog_color==expected_quad.fog_color && q.fog==expected_quad.fog);
    }
    // Re-entering the same terminal frontier cannot replay a consumed list.
    run(native_flushes[route]);flush();
    check(empty_received.size()==unsigned(variant==0));
 }
 std::cout<<"PASS "<<empty_cases<<" real empty-tail final flushes; identical CPU/RAM/SDK trace, benign yields retained, foreign GIF yields refused\n";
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
