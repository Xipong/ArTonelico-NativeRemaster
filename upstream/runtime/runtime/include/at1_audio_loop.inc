namespace ps2::at1_native_music {
namespace {
constexpr std::uint32_t lm_header=0x3a1608,lm_pre=0x399688,lm_post=0x3a1d44,
 lm_intro=0x3aa980,lm_intro_done=0x3aaa08,lm_repeat=0x3aaa38,lm_restored=0x3aaba0,lm_wrapped=0x3aabb0;
}
LoopMapping LoopMapper::consume(const LoopCapture &e) {
 const auto fail=[&](){phase=LoopMapPhase::Rejected;pending=false;return LoopMapping{};};
 const auto &t=e.t_values;const auto &d=e.d_values;const auto &h=e.h_values;const auto &j=e.j_values;
 if(phase==LoopMapPhase::Rejected)return {};
 if(e.reason!=0&&e.reason!=5)return fail();
 if(phase==LoopMapPhase::Empty){
  if(e.pc!=lm_header || !e.generation || e.archive!=0 || !e.header_hash ||
     (e.header_version!=3&&e.header_version!=4) || e.header_bytes<(e.header_version==3?48u:60u) ||
     e.header_bytes>4096 || d[14]!=1 || d[20]!=0x12020403 ||
     d[16]!=48000 || d[17]!=32 || d[18]!=2 || d[19]!=18 ||
     !d[2] || d[2]>=d[4] || d[4]>d[0] || d[2]%32 ||
     std::uint64_t(e.header_bytes)+std::uint64_t(d[2]/32)*36!=d[3] ||
     std::uint64_t(e.header_bytes)+((std::uint64_t(d[4])+31)/32)*36!=d[5] ||
     t[0] || t[1] || t[2] || t[4] || t[5] || d[11])return fail();
  generation=e.generation;archive=e.archive;member=e.member;owners={e.h,e.t,e.d,e.j};
  // Start must be block aligned; end is an exact visible-frame boundary.
  // Compressed end bytes include its final padded block; total is never rounded.
  total=d[0];start=d[2];end=d[4];start_byte=d[3];end_byte=d[5];baseline=d[10];
  phase=LoopMapPhase::Intro;return {};
 }
 if(e.generation!=generation || e.archive!=archive || e.member!=member ||
    std::array<std::uint32_t,4>{e.h,e.t,e.d,e.j}!=owners ||
    d[0]!=total || d[2]!=start || d[3]!=start_byte || d[4]!=end || d[5]!=end_byte ||
    d[14]!=1 || d[20]!=0x12020403 || d[16]!=48000 || d[17]!=32 || d[18]!=2 || d[19]!=18)
  return fail();
 const auto counters=[&](){return std::uint64_t(baseline)+published<=0xffffffffu&&
    d[10]==baseline+published&&t[0]==published;};
 const auto reset_segment=[&](){return t[2]==start&&t[3]==end-start&&!t[4]&&t[5]==start_byte;};
 const auto callback=[&](){return t[6]==lm_repeat&&t[7]==owners[0];};
 if(e.pc==lm_pre){
  const bool intro=phase==LoopMapPhase::Intro;
  const auto limit=intro?start:end-start;
  const std::uint64_t decoded=std::uint64_t(j[2]/2)*32;
  const std::uint64_t available=segment<limit?limit-segment:0;
  const auto frames=std::min(decoded,available);
  if((!intro&&phase!=LoopMapPhase::Body)||pending||!counters()||d[11]||
     t[2]!=cursor||t[4]!=segment||t[3]!=limit||segment>=limit||
     t[6]!=(intro?lm_intro:lm_repeat)||t[7]!=owners[0]||
     j[0]!=3||j[1]!=2||!j[2]||(j[2]&1)||j[2]>j[3]||!frames||decoded>8192||
     decoded>((available+31)/32)*32||frames!=std::min(decoded,std::uint64_t(d[9]))||
     std::uint64_t(baseline)+published+frames>0xffffffffu||
     std::uint64_t(t[1])+std::uint64_t(j[2])*18>0xffffffffu||
     std::uint64_t(t[5])+std::uint64_t(j[2])*18>0xffffffffu||
     // Retail StartAfs clears T+68. Intro publication counts payload bytes
     // from zero; the intro callback switches T+68 to the ADX loop byte offset.
     t[5]!=(intro ? 0u : start_byte)+std::uint64_t(segment/32)*36)return fail();
  pending=true;pending_frames=static_cast<std::uint32_t>(frames);pending_bytes=j[2]*18;
  before_bytes=t[1];before_source_bytes=t[5];
  return {true,cursor,pending_frames}; // mapping only; caller must enforce source binding and memory bounds
 }
 if(e.pc==lm_post){
  if(!pending||t[0]!=std::uint64_t(published)+pending_frames||
     d[10]!=std::uint64_t(baseline)+published+pending_frames||d[11]||
     t[2]!=std::uint64_t(cursor)+pending_frames||t[4]!=std::uint64_t(segment)+pending_frames||
     t[1]!=std::uint64_t(before_bytes)+pending_bytes||t[5]!=std::uint64_t(before_source_bytes)+pending_bytes)
   return fail();
  published+=pending_frames;cursor+=pending_frames;segment+=pending_frames;
  ++publication_pairs;pending=false;return {};
 }
 if(pending||!counters())return fail();
 if(e.pc==lm_intro){
  if(phase!=LoopMapPhase::Intro||cursor!=start||segment!=start||
     t[2]!=start||t[3]!=start||t[4]!=start)return fail();
  saved_history=e.current_history_hash;phase=LoopMapPhase::IntroTransition;return {};
 }
 if(e.pc==lm_intro_done){
  if(phase!=LoopMapPhase::IntroTransition||!reset_segment()||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Body;segment=0;return {};
 }
 if(e.pc==lm_repeat){
  if(phase!=LoopMapPhase::Body||cursor!=end||segment!=end-start||
     t[2]!=end||t[3]!=end-start||t[4]!=end-start||t[5]!=end_byte||!callback()||
     h[0]<1||h[0]>3||((h[0]==2||h[0]==3)&&!h[1])||
     e.saved_history_hash!=saved_history||h[2]==0xffffffffu)return fail();
  loop_count=h[2];phase=LoopMapPhase::RepeatTransition;return {};
 }
 if(e.pc==lm_restored){
  if(phase!=LoopMapPhase::RepeatTransition||!reset_segment()||!callback()||h[2]!=loop_count||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Restored;return {};
 }
 if(e.pc==lm_wrapped){
  if(phase!=LoopMapPhase::Restored||!reset_segment()||!callback()||h[2]!=loop_count+1||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Body;cursor=start;segment=0;++wraps;return {};
 }
 return fail();
}

namespace {
struct LoopOwner {std::uint32_t h{},t{},d{},j{},archive{},member{};std::uint64_t generation{};bool pending{};std::uint32_t boundary_budget{};LoopMapper mapper{};};
enum LoopCaptureFlags : unsigned {
 capture_sample=1, capture_preserve_tail=2, capture_arm_boundary=4, capture_read_header=8,
};
struct LoopCapturePoint {
 std::uint32_t pc;
 std::uint32_t LoopOwner::*owner;
 unsigned reg,flags;
};
// Only capture routing belongs here. Start/stop ownership and the ordered
// LoopMapper transitions remain with their existing lifecycle owners.
constexpr LoopCapturePoint loop_capture_points[] = {
 {lm_pre,        &LoopOwner::d,16,capture_sample},
 {lm_header,     &LoopOwner::t,19,capture_read_header|capture_arm_boundary},
 {lm_post,       &LoopOwner::t,18,capture_sample},
 {lm_intro,      &LoopOwner::h, 4,capture_preserve_tail},
 {lm_intro_done, &LoopOwner::h,18,capture_arm_boundary},
 {lm_repeat,     &LoopOwner::h, 4,capture_preserve_tail},
 {lm_restored,   &LoopOwner::h,17,0},
 {lm_wrapped,    &LoopOwner::h,17,capture_arm_boundary},
};
static_assert([] {
 for(std::size_t i=0;i<std::size(loop_capture_points);++i) {
  if(i&&loop_capture_points[i-1].pc>=loop_capture_points[i].pc)return false;
  if(!loop_capture_points[i].owner||loop_capture_points[i].reg>=32)return false;
 }
 return true;
}());
const LoopCapturePoint *loop_capture_point(std::uint32_t pc) {
 const auto *end=std::end(loop_capture_points);
 const auto *point=std::lower_bound(std::begin(loop_capture_points),end,pc,
  [](const LoopCapturePoint &entry,std::uint32_t address){return entry.pc<address;});
 return point!=end&&point->pc==pc?point:nullptr;
}
std::array<LoopOwner,4> loop_owners{};
std::array<LoopCapture,256> loop_records{};
LoopCaptureStats loop_stats{};
std::uint64_t loop_generation{};
std::size_t loop_sample_count{},loop_control_count{};
bool loop_range(std::uint32_t p,std::uint32_t n){return p&&!(p&3)&&p<=kRamSize-n;}
std::uint32_t loop_u32(std::uint32_t p){std::uint32_t v;std::memcpy(&v,PS2_RAM+p,4);return v;}
std::uint16_t loop_u16(std::uint32_t p){std::uint16_t v;std::memcpy(&v,PS2_RAM+p,2);return v;}
bool loop_chain(LoopOwner &o,bool initial=false){
 if(!loop_range(o.h,200))return false;
 auto t=loop_u32(o.h+4);if(!loop_range(t,168))return false;
 auto d=loop_u32(t+4);if(!loop_range(d,260))return false;
 auto j=loop_u32(d+8);if(!loop_range(j,60))return false;
 const std::uint32_t p[]={o.h,t,d,j},n[]={200,168,260,60};
 for(unsigned a=0;a<4;++a)for(unsigned b=a+1;b<4;++b)
  if(p[a]<p[b]+n[b]&&p[b]<p[a]+n[a])return false;
 if(!initial&&(o.t!=t||o.d!=d||o.j!=j))return false;
 for(const auto &other:loop_owners)if(&other!=&o&&other.h&&(other.t==t||other.d==d||other.j==j))return false;
 o.t=t;o.d=d;o.j=j;return true;
}
bool loop_sample(std::uint32_t pc,std::uint32_t reason=0){
 const auto *point=loop_capture_point(pc);
 return point&&(point->flags&capture_sample)&&reason!=5;
}
void loop_push(LoopCapture e){e.sequence=++loop_stats.observed;
 if(loop_sample(e.pc,e.reason)){
  if(loop_sample_count==128){
   std::size_t oldest=loop_records.size();
   for(std::size_t i=0;i<loop_stats.retained;++i)if(loop_sample(loop_records[i].pc,loop_records[i].reason)&&
      (oldest==loop_records.size()||loop_records[i].sequence<loop_records[oldest].sequence))oldest=i;
   loop_records[oldest]=e;++loop_stats.evicted;return;
  }++loop_sample_count;
 }else{if(loop_control_count==128){++loop_stats.dropped;return;}++loop_control_count;}
 loop_records[loop_stats.retained++]=e;
}
void loop_preserve_boundary_tail(std::uint64_t generation){
 for(unsigned count=0;count<2;++count){
  std::size_t newest=loop_records.size();
  for(std::size_t i=0;i<loop_stats.retained;++i)if(loop_records[i].generation==generation&&loop_sample(loop_records[i].pc,loop_records[i].reason)&&
    (newest==loop_records.size()||loop_records[i].sequence>loop_records[newest].sequence))newest=i;
  if(newest==loop_records.size())return;
  if(loop_control_count==128){++loop_stats.dropped;return;}
  loop_records[newest].reason=5;--loop_sample_count;++loop_control_count;
 }
}
std::uint64_t history_hash(const std::array<std::uint16_t,7>&v){
 std::uint64_t hash=14695981039346656037ull;
 for(auto x:v)for(unsigned b=0;b<2;++b){hash^=(x>>(8*b))&255;hash*=1099511628211ull;}
 return hash;
}
}
bool configure_loop_capture(std::string_view sha,bool enable){
 loop_owners={};loop_records={};loop_stats={};loop_generation=0;loop_sample_count=loop_control_count=0;
 loop_stats.enabled=enable&&sha==retail_sha256;loop_capture_enabled=loop_stats.enabled;return loop_stats.enabled;
}
void disable_loop_capture(){loop_capture_enabled=false;loop_stats.enabled=false;loop_owners={};}
LoopCaptureStats loop_capture_stats(){return loop_stats;}
std::span<const LoopCapture> loop_capture_events(){return {loop_records.data(),loop_stats.retained};}
void invalidate_loop_capture_owners(){
 loop_owners={};if(loop_stats.enabled){LoopCapture e{};e.reason=3;loop_push(e);}
}
void loop_capture_observe(const Cpu&c,std::uint32_t pc){
 if(!loop_stats.enabled)return;
 if(pc==0x3aa378){
  const auto h=c.r[4].w[0];
  // Music archive only: voice/SSE activity must not exhaust loop witnesses.
  if(c.r[5].w[0]!=0){
   for(auto &o:loop_owners){
    if(o.h&&o.h==h){
     LoopCapture e{};e.pc=pc;e.reason=2;e.h=o.h;e.generation=o.generation;e.archive=o.archive;e.member=o.member;loop_push(e);o={};
    }
   }
   return;
  }
  LoopOwner *o=nullptr;
  for(auto &x:loop_owners)if(x.h==h&&h)o=&x;
  if(!o)for(auto &x:loop_owners)if(!x.h){o=&x;break;}
  if(!o){LoopCapture e{};e.pc=pc;e.reason=4;loop_push(e);return;}
  *o={h,0,0,0,c.r[5].w[0],c.r[6].w[0],++loop_generation,true};
  if(!loop_chain(*o,true)){LoopCapture e{};e.pc=pc;e.h=h;e.reason=1;loop_push(e);*o={};}return;
 }
 if(pc==0x3a7968){
  for(auto &o:loop_owners){
   if(o.h&&o.h==c.r[4].w[0]){
    if(o.pending&&c.r[31].w[0]==0x3aa408)return;
    LoopCapture e{};e.pc=pc;e.h=o.h;e.generation=o.generation;e.reason=2;loop_push(e);o={};
   }
  }
  return;
 }
 if(pc==0x3aa4a8){
  for(auto &o:loop_owners){
   if(o.h==c.r[16].w[0]){
    if(!loop_chain(o)||PS2_RAM[o.h+1]!=1||c.r[17].w[0]!=o.archive||c.r[18].w[0]!=o.member){
     o={};
    }else{
     o.pending=false;
    }
   }
  }
  return;
 }
 if(pc==0x3aa3ac){
  for(auto &o:loop_owners){
   if(o.pending)o={};
  }
  return;
 }
 const auto *point=loop_capture_point(pc);
 if(!point)return;
 const auto owner=c.r[point->reg].w[0];
 if(!owner)return;
 for(auto &o:loop_owners){if(!o.h||o.pending||owner!=o.*(point->owner))continue;
  LoopCapture e{};e.pc=pc;e.h=o.h;e.t=o.t;e.d=o.d;e.j=o.j;e.generation=o.generation;e.archive=o.archive;e.member=o.member;
  if(!loop_chain(o)||loop_u32(o.d+124)!=o.t){e.reason=1;loop_push(e);o={};return;}
  if((point->flags&capture_read_header) && loop_range(c.r[29].w[0],8)) {
   const auto sp=c.r[29].w[0],n=c.r[17].w[0],p=loop_u32(sp);
   if(n>=24&&n<=4096&&n<=loop_u32(sp+4)&&p&&p<=kRamSize-n) {
    e.header_bytes=n;e.header_version=PS2_RAM[p+18];e.header_hash=14695981039346656037ull;
    for(unsigned i=0;i<n;++i){e.header_hash^=PS2_RAM[p+i];e.header_hash*=1099511628211ull;}
   }
  }
  const std::uint32_t ho[]={76,80,140,144,196},to[]={44,48,52,60,64,68,72,76},dd[]={24,32,40,44,48,52,72,76,104,112,136,140,144,148},jo[]={12,20,16,28,32,36};
  e.h_values[0]=PS2_RAM[o.h+2];e.h_values[1]=PS2_RAM[o.h+108];
  for(unsigned i=0;i<5;++i)e.h_values[i+2]=loop_u32(o.h+ho[i]);
  for(unsigned i=0;i<8;++i)e.t_values[i]=loop_u32(o.t+to[i]);
  for(unsigned i=0;i<14;++i)e.d_values[i]=loop_u32(o.d+dd[i]);
  e.d_values[14]=loop_u16(o.d+36);e.d_values[15]=loop_u16(o.d+38);
  e.d_values[16]=loop_u32(o.d+20);e.d_values[17]=loop_u32(o.d+16);e.d_values[18]=loop_u32(o.d+80);e.d_values[19]=loop_u32(o.d+84);e.d_values[20]=loop_u32(o.d+12);
  for(unsigned i=0;i<6;++i)e.j_values[i]=loop_u32(o.j+jo[i]);
  e.saved_history_hash=history_hash({loop_u16(o.d+166),loop_u16(o.d+168),loop_u16(o.d+170),loop_u16(o.d+172),loop_u16(o.d+174),loop_u16(o.d+176),loop_u16(o.d+178)});
  e.current_history_hash=history_hash({loop_u16(o.j+52),loop_u16(o.j+54),loop_u16(o.j+56),loop_u16(o.j+40),loop_u16(o.j+44),loop_u16(o.j+42),loop_u16(o.j+46)});
  if(point->flags&capture_preserve_tail)loop_preserve_boundary_tail(o.generation);
  if((point->flags&capture_sample)&&o.boundary_budget){e.reason=5;--o.boundary_budget;}
  if(point->flags&capture_arm_boundary)o.boundary_budget=4;
  const auto mapped=o.mapper.consume(e);e.mapping_state=static_cast<std::uint32_t>(o.mapper.phase);
  if(mapped.candidate){e.mapping_frame=mapped.source_frame;e.mapping_frames=mapped.frames;}
  loop_push(e);return;
 }
}
void write_loop_capture_json(std::ostream&out){
 out<<"{\"format\":\"at1-loop-capture-v1\",\"boot_elf_sha256\":\""<<retail_sha256<<"\",\"reason_codes\":{\"0\":\"snapshot\",\"1\":\"invalid_owner\",\"2\":\"stop\",\"3\":\"timeline_discontinuity\",\"4\":\"owner_capacity\",\"5\":\"boundary_snapshot\"},\"field_offsets\":{\"h\":[2,108,76,80,140,144,196],\"t\":[44,48,52,60,64,68,72,76],\"d\":[24,32,40,44,48,52,72,76,104,112,136,140,144,148,36,38,20,16,80,84,12],\"j\":[12,20,16,28,32,36]},\"observed\":"<<loop_stats.observed<<",\"dropped\":"<<loop_stats.dropped<<",\"evicted_samples\":"<<loop_stats.evicted<<",\"records\":[";
 std::array<std::size_t,256> order{};
 for(std::size_t i=0;i<loop_stats.retained;++i)order[i]=i;
 std::sort(order.begin(),order.begin()+loop_stats.retained,[](auto a,auto b){return loop_records[a].sequence<loop_records[b].sequence;});
 bool first=true;for(std::size_t i=0;i<loop_stats.retained;++i){const auto&e=loop_records[order[i]];
  if(!first)out<<',';
  first=false;
  out<<"{\"sequence\":"<<e.sequence<<",\"generation\":"<<e.generation<<",\"pc\":"<<e.pc<<",\"reason\":"<<e.reason<<",\"archive\":"<<e.archive<<",\"member\":"<<e.member<<",\"owners\":["<<e.h<<','<<e.t<<','<<e.d<<','<<e.j<<']';
  auto array=[&](const char*name,const auto&values){out<<",\""<<name<<"\":[";bool f=true;for(auto v:values){if(!f)out<<',';f=false;out<<v;}out<<']';};
  array("h",e.h_values);array("t",e.t_values);array("d",e.d_values);array("j",e.j_values);
  out<<",\"shadow_mapping\":{\"state\":"<<e.mapping_state<<",\"source_frame\":"<<e.mapping_frame<<",\"frames\":"<<e.mapping_frames<<",\"replacement_allowed\":false}";
  out<<",\"header\":{\"bytes\":"<<e.header_bytes<<",\"version\":"<<e.header_version<<",\"hash\":"<<e.header_hash<<"},\"saved_history_hash\":"<<e.saved_history_hash<<",\"current_history_hash\":"<<e.current_history_hash<<'}';
 }out<<"]}\n";
}

}
