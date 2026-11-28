#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <tuple>
static unsigned flush_helper_count=0,flush_yield=0,flush_dma_count=0;
static std::vector<std::pair<unsigned,unsigned>> flush_helpers;
static void test_callee(ps2::Cpu &c,unsigned unit,unsigned entry) {
    // Texture/CLUT upload and the world lighting helper are already represented
    // by the saved GS state. Only the original writer and projection run here.
    const bool flush=(unit==0x8f&&(entry==253||entry==132||entry==239)) ||
                     (unit==0x8b&&entry==123) || (unit==0x11&&entry==69) || (unit==0xe&&entry==163);
    const bool reserve=unit==1 && entry==259;
    if(reserve)st32(c.r[4].w[0]+48,0);
    if(!reserve && !flush && !((unit==0x27&&(entry==155||entry==157))||(unit==3&&(entry==92||entry==108||entry==175||entry==205))))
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
// sprite_original
// sprite_wide
// camera_rect_0_original
// camera_rect_0_native
// camera_rect_2_original
// camera_rect_2_native
// camera_rect_4_original
// camera_rect_4_native
// compact_sprite_2_original
// compact_sprite_2_wide
// compact_sprite_4_original
// compact_sprite_4_wide
// compact_camera_original
// compact_camera_native
// compact_quad_original
// compact_quad_wide
// ACTUAL WIDE CONSUMER
// ACTUAL EMPTY FLUSHES
// ACTUAL CACHED SETUP

int main(int argc,char **argv){try{
 check(argc==2);
 std::ifstream file(argv[1],std::ios::binary);
 file.read(reinterpret_cast<char*>(g_ram+0x992c78),32);
 file.read(reinterpret_cast<char*>(g_ram+0x4f56e0),20);
 file.read(reinterpret_cast<char*>(g_ram+0x4f4ffc),20);
 file.read(reinterpret_cast<char*>(g_ram+0x992a80),48);check(bool(file));
 std::array<std::uint8_t,32> sprite_headers;
 file.read(reinterpret_cast<char*>(g_ram+0x992cd8),32);
 file.read(reinterpret_cast<char*>(sprite_headers.data()),sprite_headers.size());
 file.read(reinterpret_cast<char*>(g_ram+0x562740),16);
 file.read(reinterpret_cast<char*>(g_ram+0x561ac0),20);check(bool(file));
 file.read(reinterpret_cast<char*>(g_ram+0x992c98),32);
 file.read(reinterpret_cast<char*>(g_ram+0x992cb8),32);check(bool(file));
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
 // One strip may accept the first typed replacement and refuse the
 // second, or the opposite. The ordinary atlas fallback still sees the
 // live TEX/CLUT and exactly the rolled strip vertices, once per refusal.
 {
    static std::vector<unsigned> attempts;
    static unsigned consumed_mask;
    static std::uint64_t expected_tex;
    const auto consume=[](const gs::State &state,const at1_geometry::Draw &d) {
        const unsigned ordinal=attempts.size();
        attempts.push_back(unsigned(d.vertices[0].x*16));
        check(ordinal<2 && state.ctx[(d.header.prim>>9)&1].tex0==expected_tex);
        return bool(consumed_mask & (1u<<ordinal));
    };
    for(const unsigned ctx:{0u,1u}) {
        std::array<std::uint8_t,176> packet=bytes;
        const auto put64=[&](unsigned pos,std::uint64_t word){std::memcpy(packet.data()+pos,&word,8);};
        put64(0,atlas_dma::quad_tag(ctx));put64(8,atlas_dma::quad_regs(ctx));
        for(const unsigned mask:{0u,1u,2u,3u}) {
            fresh(0);gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
            gif::render(3,packet.data(),11);
            const auto control=gs::gpu::triangles;
            const auto control_state=gs::g_state;
            check(control.size()==2 && control_state.count==2);
            expected_tex=control_state.ctx[ctx].tex0;
            atlas_dma::Kick cell{{96,0,136,63},expected_tex,0x174u|(ctx<<9)};
            fresh(0);gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
            attempts.clear();consumed_mask=mask;at1_geometry::consumer=consume;
            std::array<std::uint64_t,128> before_writes{};
            std::copy_n(gs::g_writes,before_writes.size(),before_writes.data());
            const auto primitive_count=gs::g_primitives;
            const auto put=[&](unsigned reg,unsigned qword) {
                Reg128 w;std::memcpy(&w,packet.data()+16*qword,16);gs::write_packed(reg,w);
            };
            gs::write(0,0x174u|(ctx<<9));
            gs::g_state.q=1.f;
            put(1,1);put(6+ctx,2);
            for(unsigned corner=0;corner<4;++corner) {
                put(3,3+2*corner);
                if(corner<2){put(4,4+2*corner);continue;}
                at1_geometry::Draw d{};
                d.header={0x173u|(ctx<<9),expected_tex,1.f,at1_geometry::world|at1_geometry::source_plane,
                          3,unsigned(at1_geometry::Family::qmap),{}};
                const auto &source=control[corner-2];
                for(unsigned i=0;i<3;++i) {
                    const auto &v=source[i];
                    d.vertices[i]={float(v[0])/16,float(v[1])/16,v[2],v[5],float(v[3]),float(v[4]),
                                   std::bit_cast<float>(v[6]),v[9]};
                }
                const atlas_dma::Scope fallback(cell);
                const at1_geometry::KickScope claimed(d,4);
                put(4,4+2*corner);
            }
            at1_geometry::consumer=nullptr;
            check(attempts==std::vector<unsigned>{control[0][0][0],control[1][0][0]});
            std::vector<gs::gpu::Triangle> expected;
            for(unsigned i=0;i<2;++i)if(!(mask&(1u<<i)))expected.push_back(control[i]);
            check(gs::gpu::triangles==expected && admitted.size()==expected.size());
            check(gs::g_primitives-primitive_count==2 && gs::g_writes[4]-before_writes[4]==4);
            check(gs::g_state.count==2 && gs::g_state.prim==control_state.prim &&
                  gs::g_state.ctx[ctx].tex0==expected_tex &&
                  std::memcmp(gs::g_state.queue,control_state.queue,2*sizeof(gs::Vertex))==0 &&
                  std::equal(std::begin(gs::g_state.clut),std::end(gs::g_state.clut),std::begin(control_state.clut)));
        }
    }
    std::cout<<"PASS typed Qmap claims own exactly one kick or preserve the original atlas fallback and strip FIFO\n";
 }
 auto expected=[&](const gs::gpu::Triangle &t,unsigned i){check(t[0][0]==xs[i?1:0] && t[0][1]==ys[i?1:0]);
    check(t[2][0]==xs[i?3:2] && t[2][1]==ys[i?3:2]);
    check(t[2][3]==(i?2192u:1536u)&&t[2][4]==1024u);};
 for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<9;++variant){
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
    if(variant==8 && mode)gs::queue::drop_atlas_trailer=true;
    ps2::dma_fixture::deliver(2,bank,variant==6?22:11);
    check(!gs::queue::drop_atlas_trailer);
    if(variant==7)atlas_dma::reset_epoch(); // invalidate in-flight owner, not its bytes
    if(mode)std::memset(g_ram+bank,0xff,176); // queued packet owns original bytes
    flush();
    const unsigned accepted=(variant==0||variant==6||((variant==7||variant==8)&&!mode))?2:0;
    check(admitted.size()==accepted);
    check(gs::gpu::triangles.size()==(variant==6?4u:2u));
    if(variant!=5){expected(gs::gpu::triangles[0],0);expected(gs::gpu::triangles[1],1);}
    for(const auto &a:admitted)check(a.left==96&&a.right==136&&a.top==0&&a.bottom==63);
 }
 // A valid receipt in raw bytes is not permission to bypass the ordered
 // parser: place one inside an eleven-word NOP payload and another at the
 // next real tag. An unclaimed trailing quad must still execute.
 {
    fresh(0);atlas_dma::reset_epoch();admitted.clear();gs::gpu::triangles.clear();
    gs::g_state.prmodecont=1;
    std::array<std::uint8_t,34*16> stream{};
    atlas_dma::Message m{};
    m.epoch=atlas_dma::epoch.load();m.qwc=34;m.count=2;m.stream=stream;
    constexpr std::uint64_t nop_tag[]={0x100000000000800bull,0xfull};
    std::memcpy(stream.data(),nop_tag,16);
    for(unsigned i=0;i<3;++i)
        std::memcpy(stream.data()+16+i*176,bytes.data(),bytes.size());
    m.claims[0]={16,{{96,0,136,63},1,{}}};
    m.claims[1]={192,m.claims[0].proof};
    check(atlas_dma::valid(m));
    gif::render_atlas(m);
    check(admitted.size()==2 && gs::gpu::triangles.size()==4);
    for(unsigned i=0;i<4;++i)expected(gs::gpu::triangles[i],i%2);
    check(gif::native_ui_render_ready()); // trailer reached its final boundary
 }
 // Typical packets arrive in order, but completion can visit an older
 // location after a later one. The DMA seal must sort only accepted claims
 // without reviving overwritten bytes or changing their original draw order.
 for(bool scratch:{false,true})for(bool reversed:{false,true}) {
    fresh(0);atlas_dma::reset_epoch();admitted.clear();gs::gpu::triangles.clear();
    gs::g_state.prmodecont=1;
    constexpr unsigned quad=atlas_dma::quad_bytes,count=3;
    auto *packet=scratch?g_spr:g_ram+bank;
    for(unsigned i=0;i<count;++i) {
        auto *out=packet+i*quad;
        std::memcpy(out,bytes.data(),quad);
        for(unsigned k=0;k<4;++k) {
            const auto x=xs[k]+32*i;
            std::memcpy(out+64+32*k,&x,sizeof x);
        }
    }
    const atlas_dma::Proof proof{{96,0,136,63},1,{}};
    for(unsigned i=0;i<count;++i) {
        const auto offset=(reversed?count-1-i:i)*quad;
        const std::span<const std::uint8_t,quad> quad_bytes(packet+offset,quad);
        const auto accepted=scratch?atlas_dma::scratch_cells::stage(display,offset,quad_bytes,proof)
                                   :atlas_dma::stage(bank+offset,quad_bytes,proof);
        check(accepted);
    }
    if(scratch)scratch_revision::written(quad+160,16);
    else st32(bank+quad+160,ld32(bank+quad+160));
    if(scratch)atlas_dma::scratch_cells::arm(display,kScratchpadBase,count*11);
    ps2::dma_fixture::g_ch[2].chcr=1;
    ps2::dma_fixture::deliver(2,scratch?0x80000000u:bank,count*11);
    check(gs::gpu::triangles.size()==count*2 && admitted.size()==(count-1)*2);
    for(unsigned i=0;i<count*2;++i) {
        auto tri=gs::gpu::triangles[i];
        for(auto &vertex:tri)vertex[0]-=32*(i/2);
        expected(tri,i%2);
    }
 }
 std::cout<<"PASS ordered and reverse atlas staging preserve the two live receipts and all six draws\n";
 // One bank may contain a compact RECT between two ordinary quad records.
 // Exact lengths, not the previous maximum packet size, delimit each claim.
 for(bool scratch:{false,true}) {
    fresh(0);atlas_dma::reset_epoch();
    constexpr unsigned q=atlas_dma::quad_bytes,r=atlas_dma::rect_bytes;
    std::array<std::uint8_t,q+r+q> tape{};
    std::memcpy(tape.data(),bytes.data(),q);
    std::memcpy(tape.data()+q,bytes.data(),r);
    std::memcpy(tape.data()+q+r,bytes.data(),q);
    const auto tag=atlas_dma::rect_tag(0),regs=atlas_dma::rect_regs(0);
    std::memcpy(tape.data()+q,&tag,8);std::memcpy(tape.data()+q+8,&regs,8);
    atlas_dma::Proof quad{};
    quad.cell={96,0,136,63};quad.apron=1;
    atlas_dma::Proof rect{};
    rect.rectangle_scale=.75f;
    rect.motion={atlas_dma::quad_namespace|1,(atlas_dma::epoch.load()<<32)|1};
    rect.source.kind=scene_source::qmap_rectangle;
    rect.source.version=scene_source::qmap_version;
    rect.source.camera.identity=rect.source.camera.generation=rect.source.camera.sample=1;
    const auto dst=scratch?kScratchpadBase:bank;
    auto *data=scratch?g_spr:g_ram+bank;
    std::memcpy(data,tape.data(),tape.size());
    const auto stage_quad=[&](unsigned offset){
        auto span=std::span<const std::uint8_t,q>(data+offset,q);
        return scratch?atlas_dma::scratch_cells::stage(display,offset,span,quad)
                      :atlas_dma::stage(dst+offset,span,quad);
    };
    check(stage_quad(q+r));
    check(atlas_dma::stage_rect(display,dst+q,std::span<const std::uint8_t,r>(data+q,r),rect));
    check(stage_quad(0));
    atlas_dma::Message m;
    const std::span<const std::uint8_t> original(data,tape.size());
    if(scratch)atlas_dma::scratch_cells::arm(display,dst,tape.size()/16);
    check(scratch?atlas_dma::scratch_cells::append(0x80000000u,original,true,m)
                 :atlas_dma::seal(dst,original,true,m));
    check(m.count==3 && m.claims[0].offset==0 && m.claims[1].offset==q && m.claims[2].offset==q+r);
    // Exercise the sole publisher instead of a second wire writer.
    fresh(2);
    gif::transfer_atlas(m);
    check(gs::queue::vu_messages.size()==1 && gs::queue::vu_messages.front().type==gs::queue::kGifAtlas);
    const auto &storage=gs::queue::vu_messages.front().bytes;
    const std::span<const std::uint8_t> wire(storage);
    atlas_dma::Message decoded;
    check(atlas_dma::decode(m.qwc,wire,decoded) && decoded.count==3 && atlas_dma::rectangle(decoded.claims[1].proof));
    check(!std::memcmp(decoded.stream.data(),tape.data(),tape.size()));
    decoded.claims[2].offset-=16; // overlap only the end of the shorter RECT
    check(!atlas_dma::valid(decoded));
    check(!atlas_dma::decode(m.qwc,wire.first(wire.size()-1),decoded));
 }
 std::cout<<"PASS mixed quad/RECT wire preserves adjacent source owners and rejects overlapping/truncated records\n";
 // The VU must preserve bounded claims for the actual render owner without
 // consuming them. Corrupt only the suffix and compare the original colors,
 // vertices and order. Semantic damage is refused at rendering; malformed
 // framing or a retired epoch is refused already at the queue boundary.
 for(unsigned defect:{0u,1u,2u,3u}) {
    fresh(2);atlas_dma::reset_epoch();gs::g_state.prmodecont=1;
    gs::gpu::triangles.clear();admitted.clear();
    gif::render(3,bytes.data(),11);
    const auto expected=gs::gpu::triangles;
    fresh(2);gs::g_state.prmodecont=1;gs::gpu::triangles.clear();admitted.clear();
    atlas_dma::Message m{};
    m.epoch=atlas_dma::epoch.load();m.qwc=11;m.count=1;m.stream=bytes;
    m.claims[0]={0,{{96,0,136,63},1,{}}};
    gif::transfer_atlas(m);
    check(gs::queue::vu_messages.size()==1 && gs::queue::vu_messages.front().type==gs::queue::kGifAtlas);
    auto &storage=gs::queue::vu_messages.front().bytes;
    if(defect==1)storage[176+sizeof(atlas_dma::WireHeader)]=1; // unaligned claim
    if(defect==2)storage.pop_back(); // malformed trailer framing
    if(defect==3)atlas_dma::reset_epoch();
    drain(true);
    check(gs::queue::render_messages.size()==1 && gs::gpu::triangles.empty());
    check(gs::queue::render_messages.front().type==(defect<=1 ? gs::queue::kGifAtlas : gs::queue::kGif));
    drain(false);
    check(gs::gpu::triangles==expected && admitted.size()==(defect ? 0u:2u));
 }
 std::cout<<"PASS VU forwards bounded atlas receipts without taking ownership; invalid claims keep original GIF exactly once\n";
 // A full monotonic bank has room to replace an existing owner but not
 // append a new one. After a low-address replay, the last receipt is no
 // longer the largest end. Replacing that larger address must still retire it.
 for(unsigned bank_index:{0u,1u}) {
    fresh(0);atlas_dma::reset_epoch();
    constexpr unsigned n=atlas_dma::capacity,r=atlas_dma::rect_bytes;
    const unsigned base=bank_index*atlas_dma::bank_bytes;
    auto *packet=g_spr+base;
    atlas_dma::Proof rect{};
    rect.rectangle_scale=.75f;
    rect.motion={atlas_dma::quad_namespace|1,(atlas_dma::epoch.load()<<32)|1};
    rect.source.kind=scene_source::qmap_rectangle;
    rect.source.version=scene_source::qmap_version;
    rect.source.camera.identity=rect.source.camera.generation=rect.source.camera.sample=1;
    const auto try_stage=[&](unsigned index,unsigned identity) {
        auto *out=packet+index*r;
        const auto tag=atlas_dma::rect_tag(0),regs=atlas_dma::rect_regs(0);
        std::memcpy(out,&tag,8);std::memcpy(out+8,&regs,8);
        rect.motion.part=atlas_dma::quad_namespace|identity;
        return atlas_dma::scratch_cells::stage(display,base+index*r,{out,r},rect);
    };
    for(unsigned i=0;i<n;++i)check(try_stage(i,i+1));
    check(!try_stage(n,1000));
    check(try_stage(0,1001) && try_stage(n-1,1002));
    atlas_dma::scratch_cells::arm(display,kScratchpadBase+base,n*atlas_dma::rect_words);
    atlas_dma::Message m;
    check(atlas_dma::scratch_cells::append(0x80000000u+base,{packet,n*r},true,m) && m.count==n);
    for(unsigned i=0;i<n;++i) {
        const auto id=i==0 ? 1001u : i==n-1 ? 1002u : i+1;
        check(m.claims[i].offset==i*r && m.claims[i].proof.motion.part==(atlas_dma::quad_namespace|id));
    }
 }
 std::cout<<"PASS full scratch rectangle capacity and out-of-order replacement in both banks\n";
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
 // The exact writer's two source ordinals are independent of atlas apron
 // eligibility. Compare against stock packet bytes and GS raster intake.
 for(unsigned mode=0;mode<3;++mode)for(unsigned transport=0;transport<3;++transport)
 for(unsigned ctx:{0u,1u})for(bool apron:{true,false}) {
    fresh(mode);atlas_dma::reset_epoch();
    atlas_dma::quad_lifetimes::enabled.store(true,std::memory_order_relaxed);
    const unsigned dst=transport ? kScratchpadBase+(transport-1)*8192 : bank;
    auto *p=transport ? g_spr+(dst-kScratchpadBase) : g_ram+dst;
    auto first=seed();
    const auto run=[&](auto write,Cpu cpu,int dx,bool foreign=false) {
        gs::g_state={};gs::g_state.prmodecont=foreign?0:1;
        admitted.clear();gs::gpu::triangles.clear();gs::gpu::quad_endpoints.clear();
        st32(display,dst);st32(display+4,dst);st32(display+48,0);
        st32(display+64,transport?transport-1:0);
        st8(data+67,ctx);
        for(unsigned i=0;i<4;++i)st32(data+12*i,std::bit_cast<unsigned>(float(int(xs[i])+dx)/16));
        st16(data+48,96*16+8u*unsigned(!apron)); // valid source UV, not a cell edge
        write(cpu,15,0);
        check(ld32(display)==dst+176 && ld32(display+48)==11);
    };
    const auto submit=[&](unsigned count=11,bool arm=true) {
        if(transport && arm)at1_qmap_atlas::arm(display,count);
        ps2::dma_fixture::g_ch[2].chcr=1;
        ps2::dma_fixture::deliver(2,transport?0x80000000u+dst-kScratchpadBase:dst,count);
        flush();
    };
    const auto &seen=gs::gpu::quad_endpoints;
    const auto submit_and_count=[&] {
        std::array<std::uint64_t,128> writes;
        std::copy_n(gs::g_writes,writes.size(),writes.data());
        const auto setup=gs::g_setup_generation;
        const auto primitives=gs::g_primitives;
        submit();
        for(unsigned i=0;i<writes.size();++i) writes[i]=gs::g_writes[i]-writes[i];
        return std::tuple{writes,gs::g_setup_generation-setup,gs::g_primitives-primitives};
    };
    run(writer_original,first,0);
    std::array<std::uint8_t,176> original;
    std::memcpy(original.data(),p,original.size());
    const auto stock_counts=submit_and_count();
    check(seen.empty() && gs::gpu::triangles.size()==2);
    const auto stock=gs::gpu::triangles;
    const auto stock_state=gs::g_state;

    run(writer,first,0);
    check(!std::memcmp(original.data(),p,original.size()));
    check(submit_and_count()==stock_counts);
    check(seen.size()==2 && admitted.size()==(apron?2u:0u));
    check(gs::gpu::triangles==stock && gs::g_state.prim==stock_state.prim && gs::g_state.rgbaq==stock_state.rgbaq &&
          gs::g_state.uv==stock_state.uv && gs::g_state.q==stock_state.q && gs::g_state.count==stock_state.count &&
          gs::g_state.ctx[0].tex0==stock_state.ctx[0].tex0 && gs::g_state.ctx[1].tex0==stock_state.ctx[1].tex0 &&
          std::equal(std::begin(gs::g_state.clut),std::end(gs::g_state.clut),std::begin(stock_state.clut)));
    check(seen[0].ordinal==0 && seen[1].ordinal==1 && seen[0].part==seen[1].part && seen[0].lifetime==seen[1].lifetime);
    const auto start=seen[0];

    run(writer,first,16);
    check(std::memcmp(original.data(),p,original.size()));
    std::memcpy(p+176,p,176); // byte-identical, unowned neighboring draw
    submit(22);
    check(seen.size()==2 && seen[0].part==start.part && seen[0].lifetime==start.lifetime);
    check(gs::gpu::triangles.size()==4);
    auto shifted=stock;
    for(auto &t:shifted)for(auto &v:t)v[0]+=16;
    check(std::equal(shifted.begin(),shifted.end(),gs::gpu::triangles.begin()));
    check(std::equal(shifted.begin(),shifted.end(),gs::gpu::triangles.begin()+2));

    // Same-byte slot, descriptor and resource writes are rebindings; pose
    // updates above are not. Neither bank identity nor addresses alone suffice.
    auto life=start.lifetime;
    for(auto at:{slot,0x4f56e0u,0x4f4ffcu,display+128}) {
        st32(at,ld32(at));
        run(writer,first,16);
        submit();
        check(seen.size()==2 && seen[0].part==start.part && seen[0].lifetime!=life);
        life=seen[0].lifetime;
    }

    run(writer,first,0,true);
    submit();
    check(seen.empty() && admitted.empty() && gs::gpu::triangles.size()==2);

    auto unowned=first;
    unowned.r[16].w[0]=0; // exact stock packet, no original list slot
    run(writer,unowned,0);
    check(!std::memcmp(original.data(),p,original.size()));
    submit();
    check(seen.empty() && admitted.empty() && gs::gpu::triangles==stock);

    run(writer,first,0);
    if(transport)scratch_revision::written(dst-kScratchpadBase+160,16);
    else st32(dst+160,ld32(dst+160));
    submit();
    check(seen.empty() && admitted.empty() && gs::gpu::triangles==stock);

    run(writer,first,0);
    atlas_dma::reset_epoch();
    submit();
    check(seen.empty() && admitted.empty() && gs::gpu::triangles==stock);
    atlas_dma::quad_lifetimes::enabled.store(false,std::memory_order_relaxed);
 }
 std::cout<<"PASS Qmap quad motion proof uses the two original kicks with or without cell apron\n";
 // Source camera -> native world placement -> local intake -> original
 // writer -> actual ordered DMA/GS kicks. The queue owns all source values.
 for(const bool compact:{false,true})
 for(const unsigned owners:{0u,1u,2u,3u})
 for(unsigned mode=0;mode<3;++mode)for(bool scratch:{false,true})for(bool apron:{false,true})
 for(unsigned accepted:{0u,1u,2u,3u,4u,5u,6u}) {
    // Compact records must retain their stock sampler; do not infer an apron.
    if(compact && apron)continue;
    const bool motion_enabled=owners&1, camera_enabled=owners&2;
    if(!owners && accepted)continue;
    const bool reset_before_writer=accepted==5;
    if(reset_before_writer && !camera_enabled)continue;
    const bool direct_resume=accepted==6;
    if(direct_resume && (!compact || !camera_enabled))continue;
    const bool has_source=owners && !reset_before_writer && !direct_resume;
    fresh(mode);atlas_dma::reset_epoch();admitted.clear();gs::gpu::triangles.clear();
    auto &seen=gs::gpu::quad_endpoints;seen.clear();gs::g_state.prmodecont=1;
    const bool cut=accepted==4;
    gs::gpu::native_atlas_attempts.clear();gs::gpu::native_atlas_accept_mask=cut?1u:(reset_before_writer || direct_resume)?0u:accepted;
    gs::gpu::native_atlas_epoch_cut=cut;
    atlas_dma::quad_lifetimes::enabled.store(motion_enabled,std::memory_order_relaxed);
    atlas_dma::quad_kick::camera_enabled.store(camera_enabled,std::memory_order_relaxed);
    constexpr unsigned context=display+128,camera=0x1060000,world=0x1061000;
    const auto destination=scratch?kScratchpadBase:bank;
    const auto prepare=[&] {
        auto c=seed();
        for(unsigned i=0;i<4 && compact;++i) {
            st16(data+10*i,(i&1?137:96)*16+8);
            st16(data+10*i+2,(i&2?64:0)*16);
        }
        if(compact) {
            st8(slot+32,3);c.r[31].w[0]=0x15f7d8;
            st16(data+40,2025);st8(data+43,0);st16(data+50,0);st8(data+54,255);
            st32(0x58eba8,0);st32(0xa77d1c,0x3f800000);
            st32(0xa77d20,0x44200000);st32(0xa77d24,0x43e00000);
        }
        if(!apron && !compact)st16(data+48,96*16+8); // source UV starts halfway through a texel
        st32(display,destination);st32(display+4,destination);st32(display+64,0);
        std::memset(g_ram+context+16,0,1168);
        std::memset(g_ram+camera,0,264);std::memset(g_ram+world,0,64);
        for(unsigned i=0;i<4;++i) {
            st32(context+80+20*i,0x3f800000);st32(world+20*i,0x3f800000);
            if(i<3)st32(context+336+20*i,0x3f800000);
        }
        const auto putf=[](unsigned at,float f){st32(at,std::bit_cast<unsigned>(f));};
        putf(context+144,1024);putf(context+164,1024);
        putf(context+176,2048);putf(context+180,2048);putf(context+184,-1024);
        putf(context+188,1);putf(context+200,65000000);
        putf(camera+232,1);
        putf(slot+16,12);putf(slot+20,8);putf(slot+24,1024);putf(slot+28,1);
        for(unsigned i=0;i<4;++i) {
            if(compact) {
                st16(data+10*i+4,(i&1)?32:-32);st16(data+10*i+6,(i&2)?32:-32);
                st16(data+10*i+8,0);
            } else {
                putf(data+12*i,(i&1)?32.f:-32.f);putf(data+12*i+4,(i&2)?32.f:-32.f);
                putf(data+12*i+8,0);
            }
        }
        field_camera::publish(c,context,camera,world);
        check(field_camera::find(context));
        c.r[19].w[0]=c.r[22].w[0]=context;c.r[30].w[0]=context+80;
        c.r[21].w[0]=context+144;c.r[20].w[0]=context+336;
        c.r[23].w[0]=c.r[18].w[0]=context+208;c.r[15].w[0]=slot+16;
        st32(sp+28,context+384);
        at1_qmap_atlas::prepare_field_scene_basis(c);
        check(at1_qmap_atlas::quad_source::placement.context==(owners ? context : 0u));
        return c;
    };
    auto c=prepare();
    const auto resume_stack=[](Cpu &state) {
        at1_qmap_atlas::prepare_source_corners<4,3>(state);
        // Restore the original half-written XYZ staging at the real resume.
        // The full intake above is only used to seed stale receipt ownership.
        const auto stack=state.r[29].w[0];
        std::memcpy(PS2_RAM+stack+96,PS2_RAM+stack+32,64);
    };
    if(direct_resume)resume_stack(c);
    if(compact)compact_camera_original(c,direct_resume?57u:0u,0);else writer_original(c,15,0);
    check(ld32(display)==destination+176);
    auto *packet=scratch?g_spr:g_ram+bank;
    std::array<std::uint8_t,176> original_packet;std::memcpy(original_packet.data(),packet,176);
    auto authored=prepare();
    auto source=owners ? at1_qmap_atlas::quad_source::placement.value : scene_source::Qmap{};
    for(unsigned i=0;i<4;++i) {
        if(compact) {
            for(unsigned j=0;j<3;++j)source.local[i][j]=float(std::int16_t(ld16(data+10*i+4+2*j)));
        } else std::memcpy(source.local[i].data(),g_ram+data+12*i,12);
        source.local[i][3]=1;
    }
    // The same stack, matrices and packet cannot resurrect an old publication.
    if(reset_before_writer)atlas_dma::reset_epoch();
    if(direct_resume) {
        resume_stack(authored);
        // This stack was independently re-entered: an older normal intake
        // left a matching (but no longer authoritative) camera pending here.
        check(std::any_of(at1_qmap_atlas::quad_source::pending.begin(),
                          at1_qmap_atlas::quad_source::pending.end(),
                          [&](const auto &p){return p.sp==authored.r[29].w[0];}));
    }
    if(compact)compact_camera_native(authored,direct_resume?57u:0u,0);else writer(authored,15,0);
    check(!std::memcmp(&authored,&c,sizeof c) && !std::memcmp(packet,original_packet.data(),176));
    atlas_dma::Proof authored_proof;
    if(has_source) {
        if(scratch) {
            const auto &batch=atlas_dma::scratch_cells::batches[0];
            check(batch.count);
            authored_proof=atlas_dma::scratch_cells::banks[0][batch.count-1].proof;
        } else {
            check(atlas_dma::used);
            authored_proof=atlas_dma::pending[atlas_dma::used-1].proof;
        }
        check(authored_proof.quad && authored_proof.source.kind==scene_source::qmap_quad);
    }
    std::array<Reg128,4> projected;
    check(field_camera::qmap_corners(source,projected)==bool(owners));
    for(unsigned i=0;owners && i<4;++i) {
        const auto *xy=original_packet.data()+64+32*i;
        const auto &q=projected[i];
        check(q.w[0]==atlas_dma::word<std::uint16_t>(xy) &&
              q.w[1]==atlas_dma::word<std::uint16_t>(xy+4) &&
              (std::int32_t(q.w[2])<0?0u:q.w[2]&0xffffffu)==
                  ((atlas_dma::word<std::uint32_t>(xy+8)>>4)&0xffffffu));
    }
    if(scratch)at1_qmap_atlas::arm(display,11);
    ps2::dma_fixture::g_ch[2].chcr=1;
    gs::gpu::whole_quad_offers=0;
    ps2::dma_fixture::deliver(2,scratch?0x80000000u:bank,11);
    if(mode) {
        std::memset(packet,0,176);std::memset(g_ram+camera,0,264);
        std::memset(g_ram+context+80,0,128);std::memset(g_ram+data,0,80);
    }
    flush();
    check(gs::gpu::whole_quad_offers==unsigned(has_source));
    const std::vector<unsigned> attempts=!has_source ? std::vector<unsigned>{} : cut ? std::vector<unsigned>{0} : std::vector<unsigned>{0,1};
    check(gs::gpu::native_atlas_attempts==attempts);
    const unsigned fallback_count=cut ? 1u : !has_source ? 2u : 2-unsigned(std::popcount(accepted));
    const auto expected_seen=cut || (!has_source && (!motion_enabled || compact)) ? 0u : fallback_count;
    check(seen.size()==expected_seen && gs::gpu::triangles.size()==fallback_count &&
          admitted.size()==(apron ? fallback_count : 0u) && gs::g_state.count==2);
    for(const auto &e:seen)check(reset_before_writer || !(accepted&(1u<<e.ordinal)));
    gs::gpu::native_atlas_accept_mask=0;gs::gpu::native_atlas_epoch_cut=false;
    for(const auto &e:seen) {
        if(reset_before_writer) {check(!e.source.version);continue;}
        check(e.source.version==scene_source::qmap_version && e.source.kind==scene_source::qmap_quad);
        check(!std::memcmp(&e.source,&source,sizeof source));
    }
    if(has_source && !apron && !cut && accepted==3) {
        // Replay this actual retail-authored quad in isolation. The native
        // handoff must precede both strip kicks and leave the exact GS tail.
        const auto reset=[] {
            gif::render_reset();gs::g_state={};gs::g_state.prmodecont=1;
            gs::g_state.st=0x800000003fa00000ull;gs::gpu::triangles.clear();
            gs::gpu::native_atlas_attempts.clear();
        };
        reset();gif::render(3,original_packet.data(),11);
        const auto stock=gs::g_state;
        const auto stock_draws=gs::gpu::triangles;
        check(stock_draws.size()==2);
        reset();
        atlas_dma::Message whole{};
        whole.epoch=authored_proof.motion.lifetime>>32;whole.qwc=11;whole.count=1;whole.stream=original_packet;
        whole.claims[0]={0,authored_proof};
        check(atlas_dma::valid(whole));
        gs::gpu::whole_quad_accept=true;gs::gpu::whole_quad_offers=0;
        const auto before=gs::g_primitives,xyz=gs::g_writes[4];
        gif::render_atlas(whole);
        check(gs::gpu::whole_quad_offers==1 && gs::gpu::native_atlas_attempts.empty() && gs::gpu::triangles.empty());
        check(!std::memcmp(&stock,&gs::g_state,sizeof stock) &&
              gs::g_primitives-before==2 && gs::g_writes[4]-xyz==4);
        for(unsigned i=0;i<4;++i) {
            const auto &v=gs::gpu::whole_quad_vertices[i];
            const auto &t=stock_draws[i>=3?1:0][i>=3?2:i];
            check(v.x==t[0] && v.y==t[1] && v.z==t[2] && v.u==t[3] && v.v==t[4] && v.f==t[9]);
        }
        // A matching ADC operand forbids the whole fast path but must still
        // assemble the next strip endpoint, from the typed value alone.
        auto adc_stream=original_packet;
        adc_stream[64+2*32+13]|=0x80;
        whole.stream=adc_stream;
        whole.claims[0].proof.quad.flags|=1u<<2;
        reset();gif::render(3,adc_stream.data(),11);
        const auto adc_state=gs::g_state;
        const auto adc_draws=gs::gpu::triangles;
        check(adc_draws.size()==1);
        reset();gs::gpu::whole_quad_offers=0;
        const auto adc_writes=gs::g_writes[0x0c];
        gif::render_atlas(whole);
        check(!gs::gpu::whole_quad_offers && gs::gpu::native_atlas_attempts==std::vector<unsigned>{1} &&
              gs::gpu::triangles==adc_draws && gs::g_writes[0x0c]==adc_writes+1 &&
              !std::memcmp(&adc_state,&gs::g_state,sizeof adc_state));
        gs::gpu::whole_quad_accept=false;
    }
    atlas_dma::quad_lifetimes::enabled.store(false,std::memory_order_relaxed);
    atlas_dma::quad_kick::camera_enabled.store(false,std::memory_order_relaxed);
 }
 std::cout<<"PASS full and compact preprojection Qmap source values survive all ordered queue and bank modes with arbitrary UV, edges, and motion on/off\n";
 // Real camera endpoints transit the original two packet
 // positions with the original alpha and CLUT state. No stock byte
 // changes; the optional typed source claim is independent ownership.
 for(const unsigned kind:{0u,2u,4u})for(const unsigned location:{0u,1u,2u})
 for(bool retire:{false,true})for(bool inset:{false,true})for(bool panorama:{false,true}) {
    if(inset && (kind!=0 || retire || panorama))continue;
    if(panorama && (kind!=0 || retire))continue;
    fresh(location);atlas_dma::reset_epoch();
    g_options.widescreen=panorama;
    gs::authored_scene::wide_geometry_owner.store(panorama);
    ::at1::camera::publish_x_scale(panorama ? .75f : 1.f);
    atlas_dma::quad_kick::camera_enabled.store(true,std::memory_order_relaxed);
    constexpr unsigned chart=display+128,camera=0x1060000,world=0x1061000;
    const unsigned ctx=location==2?1:0;
    const unsigned prefix=kind==4?32:0;
    constexpr std::uint64_t alpha=0x5800000044ull;
    const unsigned qwc=(112+prefix)/16;
    const unsigned dst=location?kScratchpadBase+(location-1)*atlas_dma::bank_bytes:bank;
    auto *packet=location?PS2_SPR+(dst-kScratchpadBase):PS2_RAM+dst;
    const auto putf=[](unsigned at,float f){st32(at,std::bit_cast<unsigned>(f));};
    const auto prepare=[&] {
        auto c=seed();
        st32(display,dst+prefix);st32(display+4,dst);st32(display+48,prefix/16);
        if(prefix) {
            st64(dst,0x1000000000008001ull);st64(dst+8,0xe); // ordered PACKED A+D
            st64(dst+16,alpha);st64(dst+24,0x42+ctx);
        }
        st32(display+64,location?location-1:0);st32(display+100,0);
        st32(slot,0x562740);st8(slot+32,kind);
        if(!kind) {
            std::copy(sprite_headers.begin(),sprite_headers.end(),g_ram+0x992c58);
            for(unsigned i=0;i<2;++i) {
                putf(data+12*i,i?32.5f:-32.25f);putf(data+12*i+4,i?28.5f:-28.75f);putf(data+12*i+8,i?8.25f:0.f);
                st16(data+24+4*i,i?4096:2296);st16(data+26+4*i,i?1648:0);
            }
        } else for(unsigned i=0;i<2;++i) {
            st16(data+10*i,i?4096:2296);st16(data+10*i+2,i?1648:0);
            st16(data+10*i+4,i?32:-32);st16(data+10*i+6,i?28:-28);st16(data+10*i+8,i?8:0);
        }
        const unsigned handle=ld16(0x561ac0), table=0xadeae0+handle*320;
        st32(table,0xffffffff);st16(table+16,0);st64(table+32,tex0);
        if(!kind) {
            st16(data+32,handle);st8(data+35,ctx);st8(data+36,0);st8(data+40,255);
            putf(0x56e288,inset ? .75f : 1.f);putf(0x56e28c,1);
        } else {
            st16(data+20,handle);st8(data+23,ctx);
            st16(data+24,0);st8(data+25,77);st16(data+30,0);st8(data+34,255);st8(data+47,77);
        }
        st32(0x58eba8,0);
        const unsigned clip=kind==4?0xa77d14:kind==2?0xa77d08:0xa77cf0;
        putf(clip,640);putf(clip+4,448);putf(clip-4,1);
        std::memset(g_ram+chart+16,0,1168);
        std::memset(g_ram+camera,0,264);std::memset(g_ram+world,0,64);
        for(unsigned i=0;i<4;++i) {
            putf(chart+80+20*i,1);putf(world+20*i,1);
            if(i<3)putf(chart+336+20*i,1);
        }
        putf(chart+144,1024);putf(chart+164,1024);
        putf(chart+176,2048);putf(chart+180,2048);putf(chart+184,-1024);
        putf(chart+188,1);putf(chart+200,65000000);putf(camera+232,1);
        putf(slot+16,panorama ? (location==2 ? 390.f : -390.f) : 12.f);putf(slot+20,8);putf(slot+24,1024);putf(slot+28,1);
        field_camera::publish(c,chart,camera,world);check(field_camera::find(chart));
        c.r[19].w[0]=c.r[22].w[0]=chart;c.r[30].w[0]=chart+80;
        c.r[21].w[0]=chart+144;c.r[20].w[0]=chart+336;
        c.r[23].w[0]=c.r[18].w[0]=chart+208;c.r[15].w[0]=slot+16;
        c.r[31].w[0]=kind==0?0x15f79c:kind==2?0x15f7c4:0x15f7ec;
        st32(sp+28,chart+384);
        at1_qmap_atlas::prepare_field_scene_basis(c);
        check(at1_qmap_atlas::quad_source::placement.context==(at1_qmap_atlas::quad_source::camera_enabled()?chart:0u));
        return c;
    };
    auto old=prepare();
    if(kind==0)camera_rect_0_original(old,0,0);
    else if(kind==2)camera_rect_2_original(old,0,0);else camera_rect_4_original(old,0,0);
    if(panorama) {
        check(ld32(display)==dst); // genuinely rejected by the original 4:3 gate
        atlas_dma::quad_kick::camera_enabled.store(false,std::memory_order_relaxed);
        old=prepare();camera_rect_0_native(old,0,0); // prior widescreen-only writer
        atlas_dma::quad_kick::camera_enabled.store(true,std::memory_order_relaxed);
    }
    check(ld32(display)==dst+112+prefix);
    std::array<std::uint8_t,144> stock;std::memcpy(stock.data(),packet,qwc*16);
    const auto native=[&] {
        auto driver=prepare();
        if(kind==0)camera_rect_0_native(driver,0,0);
        else if(kind==2)camera_rect_2_native(driver,0,0);else camera_rect_4_native(driver,0,0);
        return driver;
    };
    // Keep the previously supported motion kick for kind 0 with an authored
    // inset. In the shared camera case the actual GIF packet stays untouched.
    static unsigned inset_kicks;
    if(inset)at1_geometry::consumer=[](const gs::State &,const at1_geometry::Draw &) {
        ++inset_kicks;return false;
    };
    const auto driver=native();
    check(!std::memcmp(&driver,&old,sizeof old));
    if(!inset)check(!std::memcmp(stock.data(),packet,qwc*16));
    else {
        check(at1_qmap_atlas::sprite_draw(packet+16,ctx).has_value());
        auto observed=stock;
        std::memcpy(observed.data(),packet,112);
        for(auto tail:{40u,56u,88u})std::memcpy(observed.data()+tail,stock.data()+tail,8);
        check(observed==stock);
    }
    if(retire)atlas_dma::reset_epoch();
    if(location)at1_qmap_atlas::arm(display,qwc);
    atlas_dma::Message msg;
    const auto bytes=std::span<const std::uint8_t>(packet,qwc*16);
    const bool sealed=location?atlas_dma::scratch_cells::append(0x80000000u+dst-kScratchpadBase,bytes,true,msg):
                              atlas_dma::seal(dst,bytes,true,msg);
    check(sealed==(!retire && !inset));
    if(retire)continue;
    if(inset) {
        gs::g_state={};gs::g_state.prmodecont=1;gs::gpu::triangles.clear();
        inset_kicks=0;gif::render(3,packet,7);
        check(inset_kicks==1 && gs::gpu::triangles.size()==1);
        at1_geometry::consumer=nullptr;
        continue;
    }
    check(msg.count==1 && msg.claims[0].offset==prefix && atlas_dma::valid(msg));
    const auto &proof=msg.claims[0].proof;
    check(proof.source.kind==scene_source::qmap_rectangle && !proof.apron &&
          proof.rectangle_scale==::at1::camera::active_x_scale());
    std::array<Reg128,2> camera_points;
    check(field_camera::qmap_rect_corners(proof.source,camera_points));
    check(camera_points[0].w[0]!=camera_points[1].w[0] && camera_points[0].w[2]!=camera_points[1].w[2]);
    for(unsigned i=0;i<2;++i) {
        const auto *xy=stock.data()+prefix+64+32*i;
        const auto &q=camera_points[i];
        check(q.w[0]==atlas_dma::word<std::uint16_t>(xy) &&
              q.w[1]==atlas_dma::word<std::uint16_t>(xy+4) &&
              (std::int32_t(q.w[2])<0?0u:q.w[2]&0xffffffu)==
                  ((atlas_dma::word<std::uint32_t>(xy+8)>>4)&0xffffffu));
    }
    const auto reset_gs=[] {
        gs::g_state={};gs::g_state.prmodecont=1;gs::gpu::triangles.clear();
        gs::g_state.st=0x800000003fa00000ull;
        gs::g_state.uv=0x01230456u;
        gs::g_state.queue[2].x=778;
    };
    reset_gs();
    const auto geometry_writes=gs::g_writes[4], material_writes=gs::g_writes[6+ctx], drawn=gs::g_primitives;
    gif::render(3,stock.data(),qwc);
    const auto stock_draw=gs::gpu::triangles;
    const auto stock_state=gs::g_state;
    const auto xyz_writes=gs::g_writes[4]-geometry_writes, tex_writes=gs::g_writes[6+ctx]-material_writes;
    check(stock_draw.size()==1 && gs::g_primitives==drawn+1 && xyz_writes==2 && tex_writes==1 &&
          (!prefix || stock_state.ctx[ctx].alpha==alpha));
    static std::vector<at1_geometry::Draw> rect_draws;
    static std::uint64_t active_alpha;
    static int fifo_at_offer;
    static bool accept;
    at1_geometry::consumer=[](const gs::State &state,const at1_geometry::Draw &draw) {
        rect_draws.push_back(draw);active_alpha=state.ctx[(draw.header.prim>>9)&1].alpha;
        fifo_at_offer=state.count;
        return accept;
    };
    for(bool take:{false,true}) {
        reset_gs();rect_draws.clear();accept=take;
        const auto xyz_before=gs::g_writes[4], material_before=gs::g_writes[6+ctx], draws_before=gs::g_primitives;
        native();
        if(location)at1_qmap_atlas::arm(display,qwc);
        ps2::dma_fixture::g_ch[2].chcr=1;
        ps2::dma_fixture::deliver(2,location?0x80000000u+dst-kScratchpadBase:dst,qwc);
        if(location)std::memset(packet,0,qwc*16); // queued owns data, not the released source bank
        flush();
        check(rect_draws.size()==1 && gs::gpu::triangles.size()==!take &&
              (take || gs::gpu::triangles==stock_draw));
        check(!fifo_at_offer && active_alpha==stock_state.ctx[ctx].alpha &&
              !std::memcmp(&gs::g_state,&stock_state,sizeof stock_state) &&
              gs::g_writes[4]-xyz_before==xyz_writes && gs::g_writes[6+ctx]-material_before==tex_writes &&
              gs::g_primitives-draws_before==1);
        const auto &draw=rect_draws.front();
        check(draw.header.count==2 && draw.vertices[0].z!=draw.vertices[1].z &&
              draw.vertices[0].fog==(kind==4?77u:255u) && draw.vertices[1].fog==draw.vertices[0].fog);
    }
    // Even a well-formed source claim cannot take over a differing point.
    auto mismatch=msg;
    mismatch.stream={stock.data(),qwc*16};
    mismatch.claims[0].proof.source.local[0][0]+=4.f;
    reset_gs();rect_draws.clear();accept=true;
    gif::render_atlas(mismatch);
    check(rect_draws.empty() && gs::gpu::triangles==stock_draw);
    at1_geometry::consumer=nullptr;
 }
 atlas_dma::quad_kick::camera_enabled.store(false,std::memory_order_relaxed);
 ::at1::camera::publish_x_scale(.75f);
 std::cout<<"PASS full and compact RECT sources transfer directly with exact retail camera, wide edges, insets, alpha, material and original FIFO across ordered queues\n";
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
    auto *packet=ram ? g_ram+destination : g_spr+(destination-kScratchpadBase);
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
 // The completed kind3 quad uses the original two ordered GIF/GS kicks.
 // Compare every vertex/state field with the same geometry moved in bounds.
 for(unsigned bank_index:{0u,1u})for(bool right:{false,true}) {
    const auto dest=kScratchpadBase+8192*bank_index;
    auto *packet=PS2_SPR+8192*bank_index;
    const auto draw=[&](auto writer,int dx,float scale,bool owner=true,unsigned caller=0x15f7d8) {
        auto c=seed();
        const auto st=sp-288;
        st8(slot+32,3);st32(0xa77d20,0x44200000);st32(0xa77d24,0x43e00000);
        st32(display,dest);st32(display+4,dest);st32(display+48,0);
        st32(display+64,bank_index);st32(display+100,0);
        const unsigned handle=ld16(0x4f4ffc);
        st16(data+40,handle);st8(data+43,bank_index);
        st16(data+50,0);st8(data+54,173);st32(0x58eba8,0);
        c.r[29].w[0]=st;c.r[16].w[0]=data;c.r[17].w[0]=display;c.r[18].w[0]=display+128;
        std::memcpy(PS2_RAM+st,PS2_RAM+0x992c78,32);
        st64(st+256,slot);st64(st+264,0);st64(st+272,0);st64(st+280,caller);
        Reg128 tint{}; tint.w[0]=51;tint.w[1]=109;tint.w[2]=137;tint.w[3]=93;
        st128(st+224,tint);
        c.r[11].d[0]=c.r[10].d[0]=0;
        for(unsigned i=0;i<4;++i){
            const unsigned col=(i&1)^bank_index,row=i>>1;
            const int x=(col?25966:22350)-int(row)*180+dx;
            const unsigned y=26400+row*3200+col*53;
            c.r[11].d[0]|=x>=1728*16;c.r[10].d[0]|=x<(1728+640)*16;
            Reg128 xy{};xy.w[0]=x;xy.w[1]=y;xy.w[2]=1700+i*31;xy.w[3]=1;
            st128(st+160+16*i,xy);
            Reg128 uv{};uv.w[0]=2048+(col?768:0)+row*10;uv.w[1]=1024+row*700+col*16;
            st128(st+96+16*i,uv);
            st16(data+10*i,std::uint16_t(uv.w[0]));st16(data+10*i+2,std::uint16_t(uv.w[1]));
        }
        c.r[9].d[0]=c.r[8].d[0]=1;
        g_options.widescreen=true;gs::authored_scene::wide_geometry_owner.store(owner);
        ::at1::camera::publish_x_scale(scale);
        std::memset(packet,0x75,8192);
        writer(c,0,0);
        check(c.pc==caller && c.r[29].w[0]==sp);
        gs::gpu::triangles.clear();gs::g_state.prmodecont=1;
        if(ld32(display)>dest)gif::render(3,packet,11);
        return ld32(display)-dest;
    };
    constexpr int middle=6300;
    const int side=right?16750:170;
    constexpr float wide14=::at1::camera::x_scale({14,9});
    check(draw(compact_quad_original,middle,1)==176 && gs::gpu::triangles.size()==2);
    const auto core=gs::gpu::triangles;
    const auto prim=gs::g_state.prim, state_tex0=gs::g_state.ctx[bank_index].tex0;
    std::array<std::uint8_t,176> original;std::memcpy(original.data(),packet,176);
    check(draw(compact_quad_wide,middle,1)==176 && !std::memcmp(original.data(),packet,176));
    check(draw(compact_quad_original,side,.75f)==0 && gs::gpu::triangles.empty());
    check(draw(compact_quad_wide,side,1)==0);
    check(draw(compact_quad_wide,side,wide14)==0);
    check(draw(compact_quad_wide,right?16150:1000,wide14)==176);
    check(draw(compact_quad_wide,side,.75f,false)==0);
    check(draw(compact_quad_wide,side,.75f,true,0x15f7b0)==0);
    check(draw(compact_quad_wide,side,.75f)==176 && gs::gpu::triangles.size()==2);
    auto expected=core;
    for(auto &tri:expected)for(auto &v:tri)if(v[1])v[0]+=side-middle;
    check(gs::gpu::triangles==expected && gs::g_state.prim==prim && gs::g_state.ctx[bank_index].tex0==state_tex0);
    wide_consumer::live::scene_output.x_scale=.75f;
    std::uint32_t draw_setup[40]{};
    constexpr std::uint32_t scissor_x=639u<<16,scissor_y=447u<<16;
    draw_setup[2]=10;draw_setup[10]=scissor_x;draw_setup[11]=scissor_y;
    for(const auto &tri:gs::gpu::triangles) {
        gs::Vertex vertices[3]{};
        for(unsigned i=0;i<3;++i) {vertices[i].x=tri[i][0];vertices[i].y=tri[i][1];}
        int box[4];
        std::uint32_t record[28]{};
        check(gs::gpu::prim_setup::triangle(record,box,vertices,1728*16,1824*16,1.f,scissor_x,scissor_y,true,false));
        check(box[0]>box[2]); // actual GPU setup reaches its off-scissor branch
        check(wide_consumer::scene_unclipped_visible(draw_setup,record,0,nullptr));
    }
    for(const auto &tri:expected)for(const auto &v:tri)check(v[9]==173 && (v[5]>>24)==93);
 }
 ::at1::camera::publish_x_scale(.75f);
 std::cout<<"PASS compact Qmap quad reaches both original ordered wide kicks with exact texture, vertices and state\n";
 // The split 15bcb0→15c000 writer of Viola's two-vertex type-50 cell.
 // The left case uses the final projected values of a retained stock reject;
 // the centre reference moves the same sprite, with its state and UVs intact.
 constexpr auto sprite_tex0=0x20058c0621b11b00ull;
 constexpr unsigned sprite_handle=0x0a29;
 for(unsigned bank_index:{0u,1u})for(bool right:{false,true}) {
    const unsigned dest=kScratchpadBase+bank_index*8192;
    auto *packet=g_spr+bank_index*8192;
    const auto run=[&](auto writer,int dx,bool wide,bool vertical=true,bool owner=true,unsigned caller=0x15f79c,
                       bool rebind=true,unsigned ctx=0) {
        Cpu c{};
        if(rebind) {
            c=seed();
            st32(slot,0x562740);st8(slot+32,0);
        }
        st32(display,dest);st32(display+4,dest);st32(display+48,0);st32(display+64,bank_index);st32(display+100,0);
        st16(data+32,sprite_handle);st8(data+35,ctx);st8(data+40,255);
        constexpr auto material=0xadeae0+sprite_handle*320;
        st32(material,0xffffffff);st16(material+16,0);st64(material+32,sprite_tex0);
        st32(0x58eba8,0);
        c.budget=100000;c.r[29].w[0]=sp-192;c.r[16].w[0]=data;c.r[17].w[0]=display+128;c.r[18].w[0]=display;
        std::memcpy(g_ram+sp-192,sprite_headers.data(),sprite_headers.size());
        st64(sp-32,slot);st64(sp-24,0);st64(sp-16,0);st64(sp-8,caller);
        st128(sp-64,Reg128{});
        for(unsigned i=0;i<2;++i){
            st32(sp-96+i*16,unsigned((i?25966:22350)+dx));st32(sp-92+i*16,i?29693:26397);
            st32(sp-88+i*16,i?1832:1890);
            st32(sp-128+i*16,i?4096:2288);st32(sp-124+i*16,i?1648:0);
            st64(sp-120+i*16,0); // actual 15BCB0 zeroes both UV spare lanes before copying
        }
        c.r[11].d[0]=25966+dx>=1728*16;c.r[10].d[0]=22350+dx<(1728+640)*16;
        c.r[9].d[0]=vertical;c.r[8].d[0]=1;
        g_options.widescreen=wide;gs::authored_scene::wide_geometry_owner.store(owner);
        std::memset(packet,0x75,8192);
        writer(c,1,0);
        check(c.pc==caller && c.r[29].w[0]==sp);
        return ld32(display)-dest;
    };
    constexpr int center=6300;
    const int side=right?16000:0;
    check(run(sprite_original,center,false)==112 && ld32(display+48)==7);
    std::array<std::uint8_t,112> expected;
    std::memcpy(expected.data(),packet,expected.size());
    check(run(sprite_wide,center,true)==112 && std::memcmp(packet,expected.data(),expected.size())==0);
    check(run(sprite_original,side,false)==0 && !ld32(display+48));
    check(run(sprite_wide,side,true)==112 && ld32(display+48)==7);
    gs::gpu::triangles.clear();gs::g_state.prmodecont=1;
    gif::render(3,packet,7);
    check(gs::gpu::triangles.size()==1);
    const auto &rect=gs::gpu::triangles.front();
    check(rect[0][0]==unsigned(22350+side) && rect[1][0]==unsigned(25966+side));
    check(rect[0][1]==26397 && rect[1][1]==29693 && rect[0][2]==1890 && rect[1][2]==1832);
    check(rect[0][3]==2288 && rect[1][3]==4096 && rect[0][4]==0 && rect[1][4]==1648);
    check(run(sprite_wide,side,false)==0 && run(sprite_wide,side,true,false)==0 &&
          run(sprite_wide,side,true,true,false)==0 && run(sprite_wide,side,true,true,true,0x15f7b0)==0);
    const int farther=right?19000:-100;
    check(run(sprite_wide,farther,true)==0);
    ::at1::camera::publish_x_scale(.5f);
    check(run(sprite_wide,farther,true)==112 && ld32(display+48)==7);
    check(run(sprite_wide,farther,true,false)==0);
    ::at1::camera::publish_x_scale(1.f);
    check(run(sprite_wide,side,true)==0);
    ::at1::camera::publish_x_scale(.75f);
    for(const unsigned kind:{2u,4u}) {
    const auto original=kind==4 ? compact_sprite_4_original : compact_sprite_2_original;
    const auto wide=kind==4 ? compact_sprite_4_wide : compact_sprite_2_wide;
    const auto compact=[&](auto writer,int dx,float scale,bool vertical=true,bool owner=true,
                          unsigned return_pc=0) {
        if(!return_pc)return_pc=kind==4 ? 0x15f7ec : 0x15f7c4;
        auto c=seed();
        st32(slot,0x562740);st8(slot+32,kind);
        st32(display,dest);st32(display+4,dest);st32(display+48,0);st32(display+64,bank_index);st32(display+100,0);
        st16(data+20,sprite_handle);st8(data+23,0);st16(data+30,0);st8(data+34,255);
        st16(data+24,0);
        st8(data+47,77);
        st32(kind==4?0xa77d14:0xa77d08,0x44200000);
        st32(kind==4?0xa77d18:0xa77d0c,0x43e00000);
        c.budget=100000;c.r[29].w[0]=sp-192;c.r[16].w[0]=data;c.r[17].w[0]=display+128;c.r[18].w[0]=display;
        std::memcpy(g_ram+sp-192,sprite_headers.data(),sprite_headers.size());
        st64(sp-32,slot);st64(sp-24,0);st64(sp-16,0);st64(sp-8,return_pc);
        st128(sp-64,Reg128{});
        for(unsigned i=0;i<2;++i){
            st32(sp-96+i*16,unsigned((i?25966:22350)+dx));st32(sp-92+i*16,i?29693:26397);
            st32(sp-88+i*16,i?1832:1890);st32(sp-84+i*16,1);
            st32(sp-128+i*16,i?4096:2288);st32(sp-124+i*16,i?1648:0);
            st64(sp-120+i*16,0);
        }
        c.r[11].d[0]=25966+dx>=1728*16;c.r[10].d[0]=22350+dx<(1728+640)*16;
        c.r[9].d[0]=vertical;c.r[8].d[0]=1;
        g_options.widescreen=true;gs::authored_scene::wide_geometry_owner.store(owner);
        ::at1::camera::publish_x_scale(scale);
        std::memset(packet,0x75,8192);
        writer(c,1,0);
        check(c.pc==return_pc && c.r[29].w[0]==sp);
        return ld32(display)-dest;
    };
    constexpr float wide14=::at1::camera::x_scale({14,9});
    const int compact_side=right?16500:0;
    check(compact(original, center,1)==112);
    std::array<std::uint8_t,112> compact_center;
    std::memcpy(compact_center.data(),packet,compact_center.size());
    check(compact(wide,center,1)==112 && !std::memcmp(compact_center.data(),packet,112));
    check(compact(original,compact_side,.75f)==0);
    check(compact(wide,compact_side,1)==0);
    check(compact(wide,compact_side,wide14)==0);
    check(compact(wide,right?16000:1000,wide14)==112);
    check(compact(wide,compact_side,.75f,false)==0);
    check(compact(wide,compact_side,.75f,true,false)==0);
    check(compact(wide,compact_side,.75f,true,true,0x15f79c)==0);
    check(compact(wide,compact_side,.75f)==112);
    gs::gpu::triangles.clear();gs::g_state.prmodecont=1;
    gif::render(3,packet,7);
    check(gs::gpu::triangles.size()==1);
    const auto &compact_rect=gs::gpu::triangles.front();
    check(compact_rect[0][0]==unsigned(22350+compact_side) && compact_rect[1][0]==unsigned(25966+compact_side));
    check(compact_rect[0][1]==26397 && compact_rect[1][1]==29693 && compact_rect[0][2]==1890 && compact_rect[1][2]==1832);
    check(compact_rect[0][3]==2288 && compact_rect[1][3]==4096 && compact_rect[0][4]==0 && compact_rect[1][4]==1648);
    if(kind==4)check(compact_rect[0][9]==77 && compact_rect[1][9]==77);
    }
    ::at1::camera::publish_x_scale(.75f);
    // Same retail writer, same display role and descriptor, independently
    // projected source position. Bind without relying on equal packet hashes.
    static std::vector<at1_geometry::Draw> captured;
    static bool allow_native;
    const auto reset_frame=[] {
        gs::g_state={}; gs::g_state.prmodecont=1; gs::gpu::triangles.clear(); captured.clear();
    };
    const auto post_state=[] {
        const auto &s=gs::g_state;
        return std::tuple{s.prim,s.rgbaq,s.uv,s.q,s.count,s.ctx[0].tex0,s.ctx[1].tex0,
                          s.queue[0].x,s.queue[1].x,s.queue[0].f,s.queue[1].f};
    };
    for(unsigned mode=0;mode<3;++mode) {
        fresh(mode);
        at1_geometry::consumer=[](const gs::State &,const at1_geometry::Draw &d) {
            captured.push_back(d); return allow_native;
        };
        const auto submit=[&] {
            ps2::dma_fixture::g_ch[2].chcr=1;
            ps2::dma_fixture::deliver(2,0x80000000u+bank_index*8192,7);
            flush();
        };
        const auto context=unsigned(right);
        reset_frame();
        check(run(sprite_original,center,true,true,true,0x15f79c,true,context)==112);
        std::array<std::uint8_t,112> stock;
        std::memcpy(stock.data(),packet,stock.size());
        submit();
        check(captured.empty() && gs::gpu::triangles.size()==1);
        const auto stock_state=post_state();
        const auto stock_pixels=gs::gpu::triangles;

        reset_frame();allow_native=false;
        check(run(sprite_wide,center,true,true,true,0x15f79c,false,context)==112 && ld32(display+48)==7);
        std::array<std::uint8_t,112> tagged;
        std::memcpy(tagged.data(),packet,tagged.size());
        check(tagged!=stock && at1_qmap_atlas::sprite_draw(tagged.data()+16,context).has_value());
        for(auto tail:{40u,56u,88u})std::memcpy(tagged.data()+tail,stock.data()+tail,8);
        check(tagged==stock);
        submit();
        check(captured.size()==1);
        check(gs::gpu::triangles==stock_pixels);
        check(post_state()==stock_state);
        const auto start=captured.front();
        check(start.motion_part && start.motion_lifetime && start.header.tex0==sprite_tex0 &&
              start.header.x_scale==.75f && start.header.family==unsigned(at1_geometry::Family::qmap));
        check(start.vertices[0].x==float(22350+center)/16 && start.vertices[1].x==float(25966+center)/16 &&
              start.vertices[0].u==2288 && start.vertices[1].v==1648 && start.vertices[1].z==1832 &&
              start.vertices[0].fog==255);

        reset_frame();allow_native=true;
        check(run(sprite_wide,center+16,true,true,true,0x15f79c,false,context)==112);
        submit();
        check(captured.size()==1 && gs::gpu::triangles.empty() && gs::g_state.count==0);
        const auto &moved=captured.front();
        check(moved.motion_part==start.motion_part && moved.motion_lifetime==start.motion_lifetime &&
              moved.vertices[0].x==start.vertices[0].x+1 && moved.vertices[1].x==start.vertices[1].x+1 &&
              moved.vertices[0].u==start.vertices[0].u && moved.header.tex0==start.header.tex0);

        reset_frame();
        st32(slot,ld32(slot)); // even a same-value descriptor rebind changes owner lifetime
        check(run(sprite_wide,center,true,true,true,0x15f79c,false,context)==112);
        submit();
        check(captured.size()==1 && captured.front().motion_part==start.motion_part &&
              captured.front().motion_lifetime!=start.motion_lifetime);

        reset_frame();
        check(run(sprite_wide,center,true,true,true,0x15f79c,false,context)==112);
        atlas_dma::reset_epoch();
        submit();
        check(captured.empty() && gs::gpu::triangles==stock_pixels && post_state()==stock_state);

        reset_frame();
        check(run(sprite_wide,center,true,true,true,0x15f79c,false,context)==112);
        // Actual split inside the run: no optional typed kick, and the stock
        // TEX0, assembly and continuation still agree after the second half.
        gif::render(3,packet,4);gif::render(3,packet+4*16,3);
        check(captured.empty() && gs::gpu::triangles==stock_pixels && post_state()==stock_state);

        reset_frame();gs::g_state.prmodecont=0;
        check(run(sprite_wide,center,true,true,true,0x15f79c,false,context)==112);
        submit();
        check(captured.empty() && gs::gpu::triangles.size()==1); // incompatible PRMODE retains stock draw
        at1_geometry::consumer=nullptr;
    }
 }
 std::cout<<"PASS Viola Qmap sprite owns typed motion with exact ordinary state on refusal, reset and split\n";
 // Compare original and production alternate empty flush continuations.
 using Flush=void(*)(Cpu &,unsigned,unsigned);
 const std::array<Flush,2> stock_flushes{flush_original_0,flush_original_1};
 const std::array<Flush,2> native_flushes{flush_native_0,flush_native_1};
 unsigned empty_cases=0;
 for(unsigned mode=0;mode<3;++mode)for(unsigned route=0;route<2;++route)
 for(unsigned bank_index=0;bank_index<2;++bank_index)
 for(unsigned stop=0;stop<=4;++stop) {
    ++empty_cases;
    fresh(mode);atlas_dma::reset_epoch();
    g_options.widescreen=true;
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
    const auto run=[&](Flush f) {
        Cpu current=initial;flush_helper_count=flush_dma_count=0;flush_yield=stop;flush_helpers.clear();
        st32(timer,0);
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

