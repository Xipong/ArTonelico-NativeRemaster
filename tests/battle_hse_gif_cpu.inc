#include "gpu/setup.hpp"
#include <fstream>
namespace {
using namespace ps2;
namespace b=at1_scene_capture::hse_gif;
auto results() {
 std::vector<b::Slot> r;
 for(const auto &s:b::slots)if(s.result.complete)r.push_back(s);
 std::sort(r.begin(),r.end(),[](auto &a,auto &b){return a.sealed.offset<b.sealed.offset;});
 return r;
}
namespace cap=at1_scene_capture;
using Bytes=std::vector<std::uint8_t>;
std::array<std::uint8_t,176> quad(bool adc3,bool adc4){
 std::array<std::uint8_t,176> x{};
 store<std::uint64_t>(x.data(),0xa0aa400000008001ull);
 store<std::uint64_t>(x.data()+8,0xffffff5353535316ull);
 store<std::uint64_t>(x.data()+16,0x0000000000012345ull);
 for(unsigned i=0;i<4;++i)store<unsigned>(x.data()+32+4*i,0x80+i);
 for(unsigned i=0;i<4;++i){
  const auto a=x.data()+48+32*i;
  store<unsigned>(a,100+i);store<unsigned>(a+4,200+i);
  store<unsigned>(a+16,0x6c00+16*(i%2));store<unsigned>(a+20,0x7200+16*(i/2));
  store<unsigned>(a+24,0x4321+i);store<unsigned>(a+28,((i==2&&adc3)||(i==3&&adc4))?0x8000:0);
 }
 return x;
}
enum Kind { plain, masked, image_first, image_second_owned, held_image_gate, reset_queue, reset_held, guest_reset_queue, unwind_queue, aba, unsupported, adc_first,adc_last,adc_both, two_owned };
constexpr const char* names[]={"plain","masked","image_first","image_later_owned","held_image_gate","reset_queue","reset_held","guest_reset_queue","unwind_queue","aba","unsupported","adc3","adc4","adc34","two_owned"};
void mask(unsigned mode,bool on){
 if(mode==2){gs::queue::who=gs::queue::Role::Vu;gif::set_path3_masked(on);gs::queue::who=gs::queue::Role::Emulation;}
 else gif::set_path3_masked(on);
}
void ctl_reset(){gif::reset();}
std::pair<unsigned,unsigned> check_case(unsigned mode,unsigned bank,Kind kind){
 const auto x=quad(kind==adc_first||kind==adc_both,kind==adc_last||kind==adc_both);
 std::array<std::uint64_t,4> image{12ull|0x8000ull|(2ull<<58),0,0xffff,0xeeee}; // tag + 1 payload leaves 11
 auto run=[&](bool on){
  fresh(mode);cap::configure(on,+[]{return std::uint64_t(77);});
  gs::g_primitives=0;gs::g_setup_generation=0;std::fill_n(gs::g_writes,128,0u);
  gs::gpu::triangles.clear();
  const bool is_masked=kind==masked||kind==held_image_gate||kind==reset_held;
  const bool has_image=kind==image_first||kind==image_second_owned||kind==held_image_gate;
  if(is_masked)mask(mode,true);
  if(has_image)gif::transfer(3,reinterpret_cast<const std::uint8_t*>(image.data()),2);
  if(kind!=held_image_gate)flush();
  Bytes bytes(x.begin(),x.end());bytes.insert(bytes.end(),x.begin(),x.end());
  scratch_revision::written(bank,bytes.size());std::memcpy(g_spr+bank,bytes.data(),bytes.size());
  auto remember=[&](unsigned offset,unsigned part){
   cap::BattleHsePacket w{};w.source_frame=77;w.scratch_offset=bank+offset;w.packet=x;w.actor_id=101+part;w.resource=0xabc0+part;w.cel=13;w.ordinal=part;
   w.completed_writes={scratch_revision::snapshot80(w.scratch_offset),scratch_revision::snapshot80(w.scratch_offset+80),scratch_revision::snapshot80(w.scratch_offset+96)};
   if(on)cap::battle_hse.remember(w);
  };
  if(kind==image_first)remember(0,17);
  else {
   remember(176,18);
   if(kind==two_owned)remember(0,17); // reverse staging order; render order wins
  }
  if(kind==aba){scratch_revision::written(bank+176+56,1);g_spr[bank+176+56]^=1;scratch_revision::written(bank+176+56,1);g_spr[bank+176+56]^=1;}
  dma_fixture::g_ch[2].chcr=kind==unsupported?9:1;
  dma_fixture::deliver(2,0x80000000u|bank,22);
  if(mode) {
   const auto &queue=mode==2?gs::queue::vu_messages:gs::queue::render_messages;
   if(!is_masked || mode==2){
     const auto &q=queue.back();check(q.type==gs::queue::kGif&&q.arg0==3&&q.arg1==22);
     const bool sealed=on&&kind!=aba&&kind!=unsupported;
      check(queue.size()==(kind==held_image_gate?2u:1u)&&q.bytes.size()==bytes.size()+(sealed?(kind==two_owned?2:1)*sizeof(b::Claim):0));
      check(std::equal(bytes.begin(),bytes.end(),q.bytes.begin()));
      check(gif::stream_bytes(3,22,q.bytes.size())==bytes.size());
   }
  }
  auto ee_scan=scan_state(gif::g_scan[3]);
  if(kind==reset_queue)ctl_reset();
  if(kind==guest_reset_queue)cap::retire_for_guest_reset();
  if(kind==unwind_queue)cap::retire_battle_hse(); // only the EE writer retires, not the sealed message
  scratch_revision::written(bank,bytes.size());std::memset(g_spr+bank,0xff,bytes.size());
  flush();
  if(is_masked){
   check(gs::gpu::triangles.empty()&&results().empty());
   check(gif::g_held.data.size()==bytes.size()+(has_image?32:0));
   if(kind==reset_held){ctl_reset();flush();check(gif::g_held.data.empty()&&!gif::g_held.claim_count);}
   mask(mode,false);flush();
   if(kind==held_image_gate) {
     check(gs::gpu::triangles.empty()&&results().empty()&&gif::g_held.data.size()==176);
     mask(mode,true);mask(mode,false);flush();
   }else if(kind==masked){
     check(gs::gpu::triangles.size()==2&&results().empty()&&gif::g_held.data.size()==176);
     mask(mode,true);mask(mode,false);flush();
   }
  }
  const unsigned draw_per=kind==adc_both?0:kind==adc_first||kind==adc_last?1:2;
  const unsigned n_packets=kind==reset_held?0:has_image?1:2;
  check(gs::g_primitives==n_packets*draw_per&&gs::gpu::triangles.size()==gs::g_primitives);
  check(gs::image_qwords==(has_image?12u:0u));
  const unsigned expected=on&&(kind!=image_first&&kind!=reset_queue&&kind!=reset_held&&kind!=guest_reset_queue&&kind!=aba&&kind!=unsupported)?(kind==two_owned?2:1):0;
  check(results().size()==expected);
  for(unsigned i=0;i<expected;++i){
   const auto g=results()[i];const unsigned part=kind==two_owned?17+i:18;
   check(g.sealed.dma_sequence==1 && g.sealed.address==(0x80000000u|bank) && g.sealed.qwc==22);
   check(g.sealed.offset==176*(part-17));
   check(g.result.count==draw_per);
   for(unsigned k=0;k<g.result.count;++k){
    check(g.result.kicks[k].vertices==gs::gpu::triangles[(kind==two_owned?i:n_packets-1)*draw_per+k]);
    const auto &d=g.result.kicks[k];check(d.tex0==0x12345);
    const unsigned last=kind==adc_first?3:2+k;
     check(d.xyz2_ordinal==last+1);
    check(d.vertices[0][2]==0x4321+last-2&&d.vertices[1][2]==0x4321+last-1&&d.vertices[2][2]==0x4321+last);
    check(d.vertices[2][3]==100+last&&d.vertices[2][4]==200+last&&d.vertices[2][5]==0x83828180u);
   }
  }
  check(!b::active);
  if(on && mode==2 && bank==8192 && (kind==image_first || kind==adc_first || kind==adc_both)){
    std::printf("{\"scenario\":\"%s\"",names[kind]);cap::battle_hse.report(stdout);std::puts("}");
  }
  std::array<std::uint64_t,128> reg{};std::copy_n(gs::g_writes,128,reg.begin());
  return std::tuple(gs::gpu::triangles,gs::g_primitives,gs::image_qwords,gs::g_setup_generation,reg,ee_scan,scan_state(gif::g_scan[3]),scan_state(gif::g_paths[3]),held_state());
 };
 const auto off=run(false);check(run(true)==off);
 unsigned owned=0;for(const auto &x:results())owned+=x.result.count;
 return {results().size(),owned};
}
unsigned capture_frame{};
unsigned run_captured_packets(const char *path) {
 std::ifstream in(path,std::ios::binary);check(bool(in));
 unsigned rows=0;
 while(in.peek()!=EOF){
  std::array<std::uint32_t,8> h{};
  std::array<std::uint8_t,176> packet;
  check(bool(in.read(reinterpret_cast<char*>(h.data()),sizeof h).read(reinterpret_cast<char*>(packet.data()),packet.size())));
  const auto [frame,address,qwc,offset,actor,resource,cel,ordinal]=h;
  check(qwc<=512&&offset+176<=qwc*16&&!(offset&15));
  const unsigned bank=address&8191u?0u:(address&16383u);
  const bool earlier=offset>=176;
  const auto neighbor=earlier?offset-176:offset+176;
  check(neighbor+176<=qwc*16);
  for(unsigned mode=0;mode<3;++mode) {
   fresh(mode);capture_frame=frame;
   cap::configure(true,+[]{return std::uint64_t(capture_frame);});
   gs::gpu::triangles.clear();
   scratch_revision::written(bank,qwc*16);std::memset(g_spr+bank,0,qwc*16);
   std::memcpy(g_spr+bank+offset,packet.data(),packet.size());
   std::memcpy(g_spr+bank+neighbor,packet.data(),packet.size());
   cap::BattleHsePacket w{};w.source_frame=frame;w.scratch_offset=bank+offset;w.packet=packet;
   w.actor_id=actor;w.resource=resource;w.cel=cel;w.ordinal=ordinal;
   w.completed_writes={scratch_revision::snapshot80(w.scratch_offset),scratch_revision::snapshot80(w.scratch_offset+80),scratch_revision::snapshot80(w.scratch_offset+96)};
   cap::battle_hse.remember(w);
   dma_fixture::g_ch[2].chcr=1;dma_fixture::deliver(2,address,qwc);
   scratch_revision::written(bank,qwc*16);std::memset(g_spr+bank,0xff,qwc*16);flush();
   check(results().size()==1&&gs::gpu::triangles.size()==4);
   const auto r=results().front();
   check(r.sealed.address==address&&r.sealed.qwc==qwc&&r.sealed.offset==offset&&r.sealed.dma_sequence==1);
   check(r.result.count==2);
   for(unsigned i=0;i<2;++i){
    const auto &d=r.result.kicks[i];check(d.vertices==gs::gpu::triangles[(earlier?2u:0u)+i]);
    check(d.xyz2_ordinal==3+i);
    std::array<gs::Vertex,3> v{};
    for(unsigned j=0;j<3;++j){
     const auto* raw=packet.data()+64+32*(i+j);
     check(d.vertices[j][0]==load<unsigned>(raw)&&d.vertices[j][1]==load<unsigned>(raw+4)&&d.vertices[j][2]==load<unsigned>(raw+8));
     const auto &a=d.vertices[j];v[j]={a[0],a[1],a[2],std::uint8_t(a[5]),std::uint8_t(a[5]>>8),std::uint8_t(a[5]>>16),std::uint8_t(a[5]>>24),std::bit_cast<float>(a[6]),std::bit_cast<float>(a[7]),std::bit_cast<float>(a[8]),a[3],a[4],std::uint8_t(a[9])};
    }
    // Actual production triangle compiler, with controlled xyoffset, scissor & scale.
    namespace tri=gs::gpu::prim_setup;
    std::array<unsigned,28> rec{},scalar{};int box[4]{},ref[4]{};
    check(tri::triangle(rec.data(),box,v.data(),24000,32000,1.0f,639u<<16,447u<<16,true,false));
    check(tri::triangle_scalar(scalar.data(),ref,v.data(),24000,32000,1.0f,639u<<16,447u<<16,true,false));
    check(rec==scalar&&std::equal(box,box+4,ref)&&rec[1]==0&&box[0]<=box[2]&&box[1]<=box[3]);
   }
  }
  ++rows;
 }
 check(rows==3);return rows;
}
}
// Queue an old HSE item, request CSR.RESET, then queue another. Draining
// kSoftReset must not cancel the post-reset epoch (both queue routes).
void csr_ordering() {
 for(unsigned mode:{1u,2u}){
  fresh(mode);cap::configure(true,+[]{return std::uint64_t(77);});
  const auto packet=quad(false,false);
  auto send=[&]{
   scratch_revision::written(0,packet.size());std::memcpy(g_spr,packet.data(),packet.size());
   cap::BattleHsePacket w{};w.source_frame=77;w.packet=packet;
   w.completed_writes={scratch_revision::snapshot80(0),scratch_revision::snapshot80(80),scratch_revision::snapshot80(96)};
   cap::battle_hse.remember(w);dma_fixture::g_ch[2].chcr=1;dma_fixture::deliver(2,0x80000000,11);
  };
  gs::gpu::triangles.clear();
  send();const auto before=b::epoch.load();gs::csr_reset(0x200);check(b::epoch.load()!=before);
  send();flush();
  check(gs::gpu::triangles.size()==4); // original draws on both sides
  const auto r=results();check(r.size()==1&&r[0].sealed.dma_sequence==2&&r[0].result.count==2);
 }
}
// Complete real PATH3 fan, in the same stream after a GS material write.
static void field_fan_assembly() {
 namespace field=at1_backdrop::field_motion;
 constexpr std::uint64_t tex0=0x2005800621312fc0ull,alpha=0x3400000044ull;
 static unsigned individual{};
 at1_geometry::consumer=[](const gs::State &,const at1_geometry::Draw &d) {
    check((d.header.prim&7u)==3u && d.header.count==3 && d.motion_part && d.motion_lifetime);
    ++individual;return false;
 };
 for(const auto layer:{field::Layer::floor,field::Layer::decor,field::Layer::backdrop})
 for(const unsigned count:{3u,4u,7u,10u})for(unsigned ctx:{0u,1u})
 for(bool override_prim:{false,true})for(bool adc:{false,true})
 for(unsigned backdrop:{0u,1u,2u}) { // ordinary, marked mirror, unmarked mirror
    if(backdrop && layer!=field::Layer::backdrop)continue;
    if(layer!=field::Layer::floor && count!=4)continue;
    const bool native_offer=(backdrop || layer!=field::Layer::backdrop) && !adc;
    constexpr unsigned prefix=48;
    std::array<std::uint8_t,prefix+16+48*field::max_corners> packet{};
    const auto w64=[&](unsigned at,std::uint64_t word){std::memcpy(packet.data()+at,&word,8);};
    const auto w32=[&](unsigned at,std::uint32_t word){std::memcpy(packet.data()+at,&word,4);};
    const auto wfloat=[&](unsigned at,float f){w32(at,std::bit_cast<std::uint32_t>(f));};
    w64(0,0x1000000000008002ull);w64(8,0xe);w64(16,alpha);w64(24,0x42+ctx);
    w64(32,tex0);w64(40,0x06+ctx);
    const auto tag=(at1_backdrop::fan_tag&~0x7fffull)|count;
    w64(prefix,tag|(backdrop?at1_backdrop::extend_left:0));w64(prefix+8,at1_backdrop::fan_regs);
    for(unsigned i=0;i<count;++i) {
        const auto p=prefix+16+48*i;
        wfloat(p,float(i)*.25f);wfloat(p+4,i?float(i)*.125f:-0.f);wfloat(p+8,.375f+float(i)*.25f);
        for(unsigned j=0;j<4;++j)w32(p+16+4*j,27+28*j+3*i);
        w32(p+32,backdrop?(i==0 || i==3?27392:27904):28000+269*i+65*(i%2));
        w32(p+36,backdrop?(i<2?29500:30100):29184+113*i+73*((i*i)%11));
        w32(p+40,0xccddeeffu-337*i);
        if(adc && i==2)w32(p+44,0x8000);
    }
    const auto reset=[&] {
        fresh(0);
        gs::g_state={};gs::g_state.prim=override_prim?5u:0x15u|(ctx<<9);
        gs::g_state.prmodecont=!override_prim;gs::g_state.prmode=0x10u|(ctx<<9);
        gs::g_state.uv=0x02340103;gs::g_state.fog=0x6700000000000000ull;
        gs::g_state.ctx[ctx].xyoffset=27648;gs::g_state.ctx[ctx].frame=10ull<<16;
        gs::g_state.ctx[ctx].scissor=639u<<16;
        gs::gpu::floor_accept=false;
        gs::gpu::triangles.clear();gs::gpu::floor_shapes.clear();gs::gpu::floor_offers=0;individual=0;
    };
    const auto qwc=prefix/16+1+3*count;
    reset();
    auto count_before=gs::g_primitives,writes_before=gs::g_writes[5]+gs::g_writes[0x0d];
    gif::render(3,packet.data(),qwc);
    const auto stock=gs::gpu::triangles;
    const auto tail=gs::g_state;
    const auto primitives=gs::g_primitives-count_before,writes=gs::g_writes[5]+gs::g_writes[0x0d]-writes_before;
    const auto ordinary=count-2-adc;
    const auto extra=backdrop && !adc?2u:0u;
    check(stock.size()==ordinary+extra && primitives==ordinary && writes==count);
    if(backdrop!=2) {
        w64(prefix,tag|field::flag|(backdrop?at1_backdrop::extend_left:0));
        const auto id=field::encode({0x190000,layer,1,tex0,.75f});
        for(unsigned j=0;j<id.size()*4;++j)
            packet[prefix+field::rgba_lane(j)]=std::uint8_t(id[j/4]>>(8*(j%4)));
    }
    // Whole rejection must have no prefix effects of its own; old kicks
    // remain in the same order. Complete acceptance retires all N-2 kicks.
    for(bool permit:{false,true}) {
        reset();gs::gpu::floor_accept=permit;
        count_before=gs::g_primitives;writes_before=gs::g_writes[5]+gs::g_writes[0x0d];
        gif::render(3,packet.data(),qwc);
        const bool whole=permit && native_offer;
        check(gs::gpu::floor_offers==native_offer && individual==(!adc && !whole && backdrop!=2?ordinary+extra:0));
        check(gs::gpu::floor_shapes==(whole?stock:std::vector<gs::gpu::Triangle>{}));
        check(gs::gpu::triangles==(whole?std::vector<gs::gpu::Triangle>{}:stock));
        check(!std::memcmp(&tail,&gs::g_state,sizeof tail) &&
              gs::g_primitives-count_before==primitives && gs::g_writes[5]+gs::g_writes[0x0d]-writes_before==writes);
        if(native_offer)check(gs::gpu::floor_alpha==alpha && gs::gpu::floor_tex0==tex0);
    }
    reset();gs::gpu::floor_accept=true;
    gif::render(3,packet.data(),prefix/16+3);
    gif::render(3,packet.data()+prefix+48,qwc-prefix/16-3);
    check(gs::gpu::floor_offers==0 && gs::gpu::floor_shapes.empty() &&
          gs::gpu::triangles.size()==ordinary && std::equal(gs::gpu::triangles.begin(),gs::gpu::triangles.end(),stock.begin()));
 }
 at1_geometry::consumer=nullptr;
 std::cout<<"PASS production field fan native/stock transaction, material order and exact GS FIFO tail\n";
}

// HiP's complete list, including clipped vertices, enters the existing
// ordered draw with exactly the same state and arguments as packed XYZF2.
static void hip_path1_triangles() {
 namespace gpu=gs::gpu;
 for(unsigned corners:{3u,6u,48u}) for(unsigned prmode:{0u,64u,16u}) {
    std::vector<Reg128> packet(4+3*corners);
    packet[0].d[0]=0x2000000000000001ull;packet[0].d[1]=0xee;
    packet[1].d[0]=3;packet[1].d[1]=0;
    packet[2].d[0]=prmode;packet[2].d[1]=0x1b;
    packet[3].d[0]=0x3000000000008000ull|corners;packet[3].d[1]=0x412;
    for (unsigned i=0;i<corners;++i) {
        auto *q=&packet[4+3*i];
        for(unsigned c=0;c<4;++c) {
            q[0].w[c]=0x80000000u+c*0x10000000u+(i+1)*0x123456u;
            q[1].w[c]=0xdedaad2du+7*c+127*i;
            q[2].w[c]=0xed17a721u+0x110u*c+0x030615u*i;
        }
        q[2].w[3]=(q[2].w[3]&~0x8000u)|((i&3u)!=2u ? 0 : 0x8000u);
    }
    const auto reset=[] {
        fresh(0);
        gs::g_state={};gs::g_state.prim=6;gs::g_state.uv=0x5567a343;
        gs::g_state.ctx[0].alpha=0x4000000044ull;gs::g_state.ctx[0].zbuf=0x10000012aull;
        gpu::triangles.clear();gpu::hip_state.clear();gpu::hip_recording=true;gpu::hip_commits=0;
    };
    reset();
    const auto *data=reinterpret_cast<const std::uint8_t*>(packet.data());
    gif::render(2,data,packet.size()); // same parser/GS renderer, no PATH1 specialization
    const auto stock=gs::g_state;const auto tris=gpu::triangles;const auto mat=gpu::hip_state;
    const auto compare=scan_state(gif::g_paths[2]);
    for(unsigned split=0;split<=packet.size();++split) {
        reset();
        const auto prims=gs::g_primitives,x2=gs::g_writes[4],x3=gs::g_writes[0x0c];
        gif::render(1,data,split);
        gif::render(1,data+16*split,packet.size()-split);
        check(scan_state(gif::g_paths[1])==compare &&
              !std::memcmp(&stock,&gs::g_state,sizeof stock));
        check(gpu::triangles==tris && gpu::hip_state==mat &&
              gs::g_primitives-prims==tris.size() && gs::g_writes[4]-x2+gs::g_writes[0x0c]-x3==corners);
        check(gpu::hip_commits==(prmode!=16u && (split<=4u || split==packet.size())));
    }
 }
 gpu::hip_recording=false;
 std::cout<<"PASS HiP PATH1 exact draw order, live material and final registers across all fragment boundaries\n";
}

static void committed_particle_state() {
 namespace cut=gs::battle_particle_ordered;
 static constexpr unsigned n=3*cut::primitive_qwc;
 std::array<Reg128,n> original{};
 for(unsigned i=0;i<n;i+=cut::primitive_qwc) {
    original[i].d[0]=cut::header;
    original[i].d[1]=cut::registers;
    for(unsigned j=1;j<cut::primitive_qwc;++j) {
        original[i+j].d[0]=0x70000000234ull+unsigned(i+j)*0x10213u;
        original[i+j].d[1]=0x7b0164a45ull+unsigned(i+j)*0x1234u;
    }
    original[i+1].d[0]=0x2005800621312fc0ull+16*i;
 }
 auto stock=original;
 for(unsigned i=0;i<n;i+=cut::primitive_qwc)
    for(unsigned j=4;j<=10;j+=2)stock[i+j].d[1]|=1ull<<47;
 const auto reset=[] {
    fresh(0);
    gs::g_state={};gs::g_state.prmodecont=1;
    gs::g_state.q=-2.0f;gs::g_state.st=0x800000003fa00000ull;
    gs::gpu::triangles.clear();
 };
 reset();
 const auto before=gs::g_writes[0x0c],primitives=gs::g_primitives;
 gif::render(3,reinterpret_cast<const std::uint8_t*>(stock.data()),n);
 const auto expected=gs::g_state;
 const auto path=gif::g_paths[3];
 const auto xyz=gs::g_writes[0x0c]-before;
 check(xyz==12 && gs::g_primitives==primitives && gs::gpu::triangles.empty());
 reset();
 const auto xyz_before=gs::g_writes[0x0c];
 cut::apply_committed_state(reinterpret_cast<const std::uint8_t*>(original.data()),n);
 const auto &actual=gif::g_paths[3];
 check(!std::memcmp(&expected,&gs::g_state,sizeof expected) && gs::g_primitives==primitives &&
       gs::g_writes[0x0c]-xyz_before==xyz && gs::gpu::triangles.empty());
 check(actual.active==path.active && actual.nloop==path.nloop && actual.loop==path.loop &&
       actual.nreg==path.nreg && actual.reg==path.reg && actual.eop==path.eop &&
       actual.regs==path.regs && actual.flg==path.flg);
 // Exercise the actual EE producer and VU relay against the generic scanner.
 const auto *bytes=reinterpret_cast<const std::uint8_t*>(original.data());
 const cut::transport::Stamp stamp{42,1};
 for (unsigned mode : {1u,2u}) {
    fresh(mode);
    gif::transfer(3,bytes,n);
    const auto stock_scan=scan_state(gif::g_scan[3]);
    fresh(mode);
    check(cut::offer(stamp,{}, {bytes,16*n}));
    check(scan_state(gif::g_scan[3])==stock_scan);
    if (mode==2) {
        const auto &item=gs::queue::vu_messages.front();
        gs::queue::who=gs::queue::Role::Vu;
        gif::transfer_queued(3,item.bytes.data(),n,item.bytes.size());
        gs::queue::vu_messages.pop_front();
    }
    const auto &item=gs::queue::render_messages.front();
    const auto lease=cut::trailer(3,item.bytes.data(),n,item.bytes.size());
    check(gif::g_held.eop && lease.has_value() &&
          !std::memcmp(item.bytes.data(),bytes,16*n));
    cut::retire(*lease);
    fresh(mode);
    gif::g_scan[3].active=true; // preceding tag is not finished
    const auto busy=scan_state(gif::g_scan[3]);
    check(!cut::offer(stamp,{}, {bytes,16*n}) && scan_state(gif::g_scan[3])==busy);
    fresh(mode);
    original[cut::primitive_qwc].d[1]^=1;
    check(!cut::offer(stamp,{}, {bytes,16*n}));
    check(gs::queue::render_messages.empty() && gs::queue::vu_messages.empty());
    original[cut::primitive_qwc].d[1]^=1;
 }
 std::cout<<"PASS native particle tail matches the ADC-only GIF reference\n";
}

int main(int argc,char **argv){try{
  csr_ordering();
  field_fan_assembly();
  hip_path1_triangles();
  committed_particle_state();
 unsigned scenarios=0,sum_gif=0,sum_draw=0;
 for(unsigned k=plain;k<=two_owned;++k){
  unsigned gif=0,draw=0,n=0;
  for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}){
   if((k==reset_queue||k==guest_reset_queue||k==unwind_queue)&&mode==0)continue;
   try{const auto [g,d]=check_case(mode,bank,Kind(k));gif+=g;draw+=d;++n;}
   catch(const std::exception &e){throw std::runtime_error(std::string(names[k])+" mode="+std::to_string(mode)+" bank="+std::to_string(bank)+" "+e.what());}
  }
  std::cout<<names[k]<<" scenarios="<<n<<" gif="<<gif<<" owned_kicks="<<draw<<'\n';
  scenarios+=n;sum_gif+=gif;sum_draw+=draw;
 }
 std::cout<<"PASS scenarios="<<scenarios<<" checks="<<checks<<" GIF="<<sum_gif<<" GS kicks="<<sum_draw<<"; source fixture/real software parser and GS assembly, no GPU/retail scene\n";
 if(argc==2){const auto before=checks;const auto rows=run_captured_packets(argv[1]);std::cout<<"PASS captured_packet_rows="<<rows<<" routes_per_row=3 GIF=9 GS_kicks=18 triangle_records=18 checks="<<checks-before<<"; original packet bytes only, controlled surrounding stream/state, no GPU submission\n";}
}catch(const std::exception &e){std::cerr<<e.what()<<'\n'; return 1;}}
