int main(){using namespace live;unsigned checks=0;auto check=[&](bool v){assert(v);++checks;};
std::array<unsigned,80>s{};std::array<unsigned,112>r{};
auto reset=[&]{SC=Scene{};SD=DeferredScene{};SD2=DeferredScene{};LV={};LV.cap_bytes=1ull<<30;SC.width=2557;SC.height=1439;SC.logical_w=640;SC.logical_h=448;
s={};r={};s[0]=s[40]=2048;s[3]=s[43]=1;s[10]=s[50]=639u<<16;s[11]=s[51]=447u<<16;
s[40]|=2|16;s[52]=64;s[53]=10;s[54]=1;s[55]=10|(9<<8);
for(int i=0;i<4;++i){auto*q=r.data()+28*i;q[0]=i==0?0:1;q[1]=1;q[6]=std::bit_cast<unsigned>(640.f);q[7]=std::bit_cast<unsigned>(448.f);q[18]=std::bit_cast<unsigned>(640.f*16);q[19]=std::bit_cast<unsigned>(448.f*16);}
};
auto run=[&](unsigned count){SceneBatch b{};b.prims=r.data();b.prim_count=count;b.setups=s.data();b.setup_count=2;b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;scene_batch(b,false,~0u,{});};
reset();run(3);check(SC.valid);check(LV.ops.size()==5); // clear draw, copy, feedback draw, fresh copy, feedback draw
for(unsigned i=0;i<5;++i){check(LV.ops[i].kind==(i%2?LOp::Copy:LOp::Draw));if(i%2){check(LV.ops[i].rect[2]==2557&&LV.ops[i].rect[3]==1439);}else{check(LV.ops[i].clear==(i==0));check((LV.ops[i].src!=nullptr)==(i!=0));check(LV.ops[i].run_count==1);}}
check(LV.setups.size()==4*48);check(LV.setups[2*48+41]==8&&LV.setups[3*48+41]==8);check(LV.setups[48+41]==0);
auto*tex=s.data()+40;auto*shape=r.data()+28;
check(scene_identity_feedback(tex,shape,false));check(!scene_identity_feedback(tex,shape,true));
for(unsigned word:{12u,13u,14u}){auto v=tex[word];++tex[word];check(!scene_identity_feedback(tex,shape,false));tex[word]=v;}
for(unsigned flag:{16384u}){tex[0]|=flag;check(!scene_identity_feedback(tex,shape,false));tex[0]&=~flag;}
for(unsigned flag:{0x200u}){shape[1]|=flag;check(!scene_identity_feedback(tex,shape,false));shape[1]&=~flag;}
shape[18]=std::bit_cast<unsigned>(639.f*16);check(!scene_identity_feedback(tex,shape,false));shape[18]=std::bit_cast<unsigned>(640.f*16);
tex[7]=2u<<24;check(!scene_identity_feedback(tex,shape,false));tex[7]=0;
// A late unsupported feedback must roll back ALL this batch's queued ops,
// including its already-planned snapshots. No half-valid scene survives.
reset();r[3*28+18]=std::bit_cast<unsigned>(639.f*16);run(4);check(!SC.valid);check(LV.ops.empty()&&LV.vertices.empty()&&LV.runs.empty()&&LV.setups.empty());
reset();LV.cap_bytes=1;run(2);check(!SC.valid&&LV.ops.empty());
reset();s[50]=100|(200u<<16);s[51]=50|(99u<<16);run(2);check(SC.valid&&LV.ops.size()==3);
check(LV.ops[1].rect[0]==scene_edge(100,2557,640)&&LV.ops[1].rect[1]==scene_edge(50,1439,448));
check(LV.ops[1].rect[2]==scene_edge(201,2557,640)-scene_edge(100,2557,640));
check(LV.ops[1].rect[3]==scene_edge(100,1439,448)-scene_edge(50,1439,448));
reset();{SceneBatch b{};b.prims=r.data();b.prim_count=3;b.setups=s.data();b.setup_count=2;b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;b.frozen_snapshot=true;scene_batch(b,false,~0u,{});}
check(!SC.valid&&LV.ops.empty()); // frozen mixed batch must not gain fresh identity snapshots
// A full-surface feedback effect also owns the widescreen gutters. Its copy
// must not be narrowed by the ordinary 4:3-centered sprite projection.
reset();SC.widescreen=true;run(2);check(SC.valid&&LV.ops.size()==3);
check(LV.ops[1].rect[0]==0&&LV.ops[1].rect[1]==0&&LV.ops[1].rect[2]==2557&&LV.ops[1].rect[3]==1439);
// Fourteen source-height strips with a whole-frame GS scissor must snapshot
// only the covered native rows. Fractional endpoints leave room for both the
// continuous PC rectangle and the GS cell-coverage envelope.
for (const auto size : {std::pair{1920u,1080u},std::pair{2557u,1439u},std::pair{3840u,2160u}}) {
 for (const bool wide : {false,true}) {
  reset();SC.width=size.first;SC.height=size.second;SC.widescreen=wide;run(1);
  std::uint64_t copied=0;unsigned copies=0;
  for(unsigned strip=0;strip<14;++strip) {
   auto *part=r.data()+28;const float y=32.f*strip;
   part[5]=std::bit_cast<unsigned>(y);part[7]=std::bit_cast<unsigned>(31.9375f);
   part[16]=std::bit_cast<unsigned>(y*16);part[19]=std::bit_cast<unsigned>((y+31.9375f)*16);
   SceneBatch b{};b.prims=part;b.prim_count=1;b.setups=s.data();b.setup_count=2;
   b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;scene_batch(b,false,~0u,{});
   check(SC.valid);
  }
  for(const auto &op:LV.ops)if(op.kind==LOp::Copy){
   const auto strip=copies++;
   const auto begin=scene_edge(strip*32,SC.height,448),end=scene_edge((strip+1)*32,SC.height,448);
   check(op.rect[1]<=begin&&op.rect[1]+op.rect[3]>=end);
   check(op.rect[3]<SC.height/10);
   copied+=std::uint64_t(op.rect[2])*op.rect[3];
  }
  const auto full=14ull*SC.width*SC.height;
  check(copies==14&&copied<full/10);
  std::printf("feedback strips %ux%u wide=%u: %llu -> %llu copied pixels\n",SC.width,SC.height,unsigned(wide),
   static_cast<unsigned long long>(full),static_cast<unsigned long long>(copied));
 }
}
// Clipped-away feedback does not need a copy, but its preceding clear stays
// intact. This must not turn an otherwise owned frame into a refusal.
reset();r[28+4]=std::bit_cast<unsigned>(300.f);r[28+6]=std::bit_cast<unsigned>(20.f);
r[28+15]=std::bit_cast<unsigned>(300.f*16);r[28+18]=std::bit_cast<unsigned>(320.f*16);
s[50]=100|(199u<<16);run(2);check(SC.valid&&LV.ops.size()==1&&LV.ops[0].clear);
// Signed rational point mapping, including both signs and half ties.
for(unsigned logical:{448u,640u})for(unsigned physical:{1280u,2557u,2560u,3840u,4093u})
 for(int d=-32768;d<=32768;d+=31){auto want=static_cast<int>(std::floor(.5+double(d)*physical/(logical*16.0)));check(scene_feedback_shift(d,physical,logical)==want);}
check(scene_feedback_shift(1,2560,640)==0);check(scene_feedback_shift(2,2560,640)==1);
check(scene_feedback_shift(-2,2560,640)==0);check(scene_feedback_shift(-3,2560,640)==-1);
reset();auto *t=r.data()+28;
auto setf=[&](unsigned n,float v){t[n]=std::bit_cast<unsigned>(v);};
setf(4,100);setf(5,80);setf(6,100);setf(7,100);
setf(15,104*16);setf(16,77*16);setf(18,204*16);setf(19,177*16);
s[50]=100|(199u<<16);s[51]=80|(179u<<16);
run(2);check(!SC.valid&&LV.ops.empty()); // cannot refresh a canonical shared batch snapshot
run(1); // establish owned clear in a prior batch
{SceneBatch b{};b.prims=r.data()+28;b.prim_count=1;b.setups=s.data();b.setup_count=2;b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;scene_batch(b,false,~0u,{});}
check(SC.valid&&LV.ops.size()==3);
const int ox=scene_feedback_shift(64,2557,640),oy=scene_feedback_shift(-48,1439,448);
check(std::bit_cast<int>(LV.setups[192+44])==ox&&std::bit_cast<int>(LV.setups[192+45])==oy);
check(LV.ops[1].rect[0]==scene_edge(100,2557,640)+ox&&LV.ops[1].rect[1]==scene_edge(80,1439,448)+oy);
std::int32_t off[2];check(scene_translated_feedback(s.data()+40,t,false,off));
setf(18,205*16);check(!scene_translated_feedback(s.data()+40,t,false,off));setf(18,204*16);
setf(15,104*16+.25f);setf(18,204*16+.25f);check(!scene_translated_feedback(s.data()+40,t,false,off));
setf(15,0);setf(18,100*16);check(!scene_translated_feedback(s.data()+40,t,false,off)); // margin/wrap excluded
setf(15,104*16);setf(18,204*16);SC.width=320;check(!scene_translated_feedback(s.data()+40,t,false,off));
// Portable bilinear phase cohort: exact dyadic weights <=8 bits per axis.
for(unsigned logical:{448u,640u})for(unsigned physical:{1280u,1439u,1440u,2557u,2560u})
 for(int d=-32768;d<=32768;d+=29){std::int32_t whole=0;unsigned phase=0;const long long den=logical*16ll,num=1ll*d*physical;
  const long long q=static_cast<long long>(std::floor(double(num)/den)),rem=num-q*den;
  const bool ok=scene_feedback_phase(d,physical,logical,whole,phase);check(ok==((rem*256)%den==0));
  if(ok)check(whole==q&&phase==rem*256/den&&phase<256);
 }
reset();SC.width=2560;SC.height=1440;t=r.data()+28;
setf(4,100);setf(5,80);setf(6,100);setf(7,100);
setf(15,100*16+9);setf(16,80*16+15);setf(18,200*16+9);setf(19,180*16+15);
t[1]|=0x100;s[40]|=16384;s[50]=100|(199u<<16);s[51]=80|(179u<<16);
run(1);
{SceneBatch b{};b.prims=r.data()+28;b.prim_count=1;b.setups=s.data();b.setup_count=2;b.fbp=64;b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;b.frozen_snapshot=true;scene_batch(b,false,~0u,{});}
check(SC.valid&&LV.ops.size()==3);check(LV.setups[192+44]==0&&LV.setups[192+45]==1);
check(LV.setups[192+46]==64&&LV.setups[192+47]==104);
check(LV.ops[1].rect[2]==401);check(LV.ops[1].rect[3]==scene_edge(180,1440,448)-scene_edge(80,1440,448)+1);
unsigned phase[2]{};check(scene_bilinear_feedback(s.data()+40,t,false,off,phase));
setf(4,100.25f);check(!scene_bilinear_feedback(s.data()+40,t,false,off,phase));setf(4,100);
t[1]&=~0x100u;check(!scene_bilinear_feedback(s.data()+40,t,false,off,phase));t[1]|=0x100;
setf(16,80*16+9);setf(19,180*16+9);check(!scene_bilinear_feedback(s.data()+40,t,false,off,phase)); // non-dyadic
setf(16,80*16+15);setf(19,180*16+15);check(!scene_bilinear_feedback(s.data()+40,t,true,off,phase));
s[40]&=~16u;check(!scene_bilinear_feedback(s.data()+40,t,false,off,phase));
// Two producer banks share depth. Draw onto already cleared B without
// reopening it, then A's full clear may reuse the depth but not B's color.
for(bool aliases_color:{false,true}) {
 reset();SC.widescreen=true;run(1);
 auto *bank_b=SC.gen.get();SC.prepared_back_bank=true;SC.wide_scanout=true;
 SC.boundary=69;SC.non_movie_source=true;
 SC.depth=true;SC.zbp=192;SC.depth_pages.set(6);
 SceneBatch resumed{};resumed.prims=r.data()+28;resumed.prim_count=1;resumed.setups=s.data();resumed.setup_count=2;
 resumed.fbp=64;resumed.fbw=10;resumed.fpsm=1;resumed.maxx=639;resumed.maxy=447;
 scene_batch(resumed,false,~0u,{});
 check(SC.valid && SC.sprites==1 && LV.ops.back().g==bank_b && !LV.ops.back().clear);
 auto next=resumed;next.prims=r.data();next.fbp=96;next.zwrite=true;next.zbp=aliases_color?64:192;
 scene_batch(next,false,~0u,{});
 check(SC.fbp==96 && SC.prepared_back_bank==!aliases_color && LV.ops.back().clear);
 if(aliases_color) check(!SD.owned() && !SD2.owned());
 else check(SD.gen.get()==bank_b && SD.fbp==64 && SD.boundary==69 && SD.awaiting_source &&
            SD.sprites==1 && LV.ops.back().g!=bank_b);
}
// A wider-only draw goes to the already-cleared PC target. A long
// apron may overlap bank addresses on paper; absent a GS write it cannot
// retire a different current/retained color. The canonical control still can.
for (const bool wide : {false,true}) {
 reset();SC.widescreen=wide;run(1);
 const auto *current=SC.gen.get();
 SC.depth=true;SC.zbp=96;SC.zpsm=0x31;SC.depth_pages.set(3);
 SD.gen=make_gen(SC.width,SC.height,640,448);
 SD.fbp=96;SD.fbw=10;SD.fpsm=1;SD.boundary=68;SD.color_pages.set(3);
 const auto *retained=SD.gen.get();
 auto *p=r.data()+28;
 p[4]=std::bit_cast<unsigned>(-60.f);p[5]=std::bit_cast<unsigned>(24.f);
 p[6]=std::bit_cast<unsigned>(40.f);p[7]=std::bit_cast<unsigned>(20.f);
 s[40]=512|2048;s[41]=96;s[42]=10;s[45]=96;s[46]=0x31;s[47]=1u<<8;s[63]=0xffffff;
 SceneBatch b{};b.prims=p;b.prim_count=1;b.setups=s.data();b.setup_count=2;
 b.fbp=96;b.fbw=10;b.fpsm=1;b.zbp=96;b.zpsm=0x31;b.zte=b.zwrite=true;
 b.maxx=639;b.maxy=447;b.wide_only=true;
 scene_batch(b,false,~0u,{});
 check(SC.valid&&SC.gen.get()==current&&SD.owned()&&SD.gen.get()==retained&&LV.ops.size()==1);
 b.fbp=s[41]=64;
 scene_batch(b,false,~0u,{});
 check(SC.valid&&SC.gen.get()==current&&SD.owned()&&SD.gen.get()==retained);
 check(LV.ops.size()==(wide?2u:1u));
 if (wide) check(LV.ops.back().g==current&&!LV.ops.back().clear);
 b.wide_only=false;
 scene_batch(b,false,~0u,{});
 check(!SD.owned());
}
// AF is gated per shape and the expanded stock footprint may not touch a
// written page.  The immutable replacement follows its own point policy.
unsigned material[40]{}, tri[28]{};
material[0]=2u|512u|16384u; material[7]=2u<<8;
Pg writes;
check(!scene_material_af(material,tri,{},writes));
tri[1]=hw::kSceneStaticTexture;
check(scene_material_af(material,tri,{},writes));
writes.set(0);writes.set(2);
check(!scene_material_af(material,tri,{},writes));
std::array<unsigned,8> hd{};
check(scene_material_af(material,tri,hd,writes));
hd[7]=256u; check(!scene_material_af(material,tri,hd,writes)); hd[7]=0;
for(auto flag:{1u,0x100u,0x200u,0x400u}) {
  tri[1]|=flag; check(!scene_material_af(material,tri,hd,writes)); tri[1]&=~flag;
}
material[0]|=8u; check(!scene_material_af(material,tri,hd,writes));
// An effect can read a disjoint CT16 source, but pending/aliased buffers and
// the canonical near-unity tent filter must keep their existing route.
unsigned effect[40]{}, rect[28]{}; SceneEffect projected;
effect[0]=2|8|16|16384; effect[3]=1; effect[12]=64; effect[14]=2; effect[15]=8|(8u<<8); effect[24]=~0u;
rect[1]=0x101; rect[6]=std::bit_cast<unsigned>(64.f); rect[7]=std::bit_cast<unsigned>(64.f);
rect[15]=std::bit_cast<unsigned>(64.f*16); rect[18]=std::bit_cast<unsigned>(128.f*16);
rect[19]=std::bit_cast<unsigned>(32.f*16);
check(scene_disjoint_effect(effect,rect,false,false,{},projected)&&projected.shift[0]==0.5f&&projected.shift[1]==0.25f);
const char *refusal=nullptr;
check(!scene_disjoint_effect(effect,rect,false,false,writes,projected,&refusal)&&std::strstr(refusal,"may alias"));
check(!scene_disjoint_effect(effect,rect,false,true,{},projected,&refusal)&&std::strstr(refusal,"frozen-snapshot"));
check(!scene_disjoint_effect(effect,rect,true,false,{},projected));
// The same rendered sample grid and ordering proof apply to the other
// direct-color formats, including CT16S's alternate swizzle.
for (auto format : {0u, 1u, 10u}) {
    effect[14]=format;
    check(scene_disjoint_effect(effect,rect,false,false,{},projected));
    check(!scene_disjoint_effect(effect,rect,false,false,writes,projected));
}
effect[14]=0x13; check(!scene_disjoint_effect(effect,rect,false,false,{},projected));
effect[14]=2;
// Fractional X moves the GS coverage to cells 1..64, not subpixels at X=.25.
// It does not move the texture: extended X=0 still samples U=63.75.
rect[4]=std::bit_cast<unsigned>(0.25f);
check(scene_disjoint_effect(effect,rect,false,false,{},projected));
check(projected.lo[0]==1&&projected.hi[0]==65&&f(projected.prim[4])==0&&f(projected.prim[6])==66);
check(f(projected.prim[15])/16==63.75f&&f(projected.prim[18])/16==129.75f&&projected.shift[0]==0.5f);
// Preserve descending UVs when expanding the rectangle.
std::swap(rect[15],rect[18]);
check(scene_disjoint_effect(effect,rect,false,false,{},projected)&&f(projected.prim[15])/16==128.25f&&projected.shift[0]==-0.5f);
std::swap(rect[15],rect[18]);
// Near (but not exact) copies need a different, wider filter, not this lane.
rect[19]=std::bit_cast<unsigned>(64.f*16);
rect[18]=std::bit_cast<unsigned>(127.f*16);
check(!scene_disjoint_effect(effect,rect,false,false,{},projected,&refusal)&&std::strstr(refusal,"tent filtering"));
rect[18]=std::bit_cast<unsigned>(128.f*16);
effect[7]=3u<<24; check(!scene_disjoint_effect(effect,rect,false,false,{},projected));
effect[7]=0; effect[12]=65; check(!scene_disjoint_effect(effect,rect,false,false,{},projected));
effect[12]=64; effect[24]=0; check(!scene_disjoint_effect(effect,rect,false,false,{},projected));
// Exercise the real batch-to-shader setup handoff for two disjoint source
// materials, on an odd-size wide target. The same destination write makes
// the feedback alias negative control refuse and roll this batch back.
for (const auto fmt : {0u, 1u}) {
    const auto render = [&](unsigned bp) {
        reset(); SC.widescreen=true;
        s[40]=2u|16u|16384u|2048u; s[52]=bp; s[54]=fmt; s[55]=8|(8u<<8); s[64]=~0u;
        auto *p=r.data()+28;
        p[1]=0x101; p[4]=std::bit_cast<unsigned>(24.25f);
        p[5]=std::bit_cast<unsigned>(16.f);
        p[6]=std::bit_cast<unsigned>(64.f); p[7]=std::bit_cast<unsigned>(64.f);
        p[18]=std::bit_cast<unsigned>(64.f*16); p[19]=std::bit_cast<unsigned>(32.f*16);
        run(2);
    };
    render(8192);
    check(SC.valid&&SC.sprites==1&&LV.setups.size()==3*48);
    check(LV.setups[2*48+14]==fmt&&LV.setups[2*48+41]==16);
    check(f(LV.setups[2*48+44])==0.5f&&f(LV.setups[2*48+45])==0.25f);
    check(std::none_of(LV.ops.begin(),LV.ops.end(),[](const LOp &op){return op.kind==LOp::Copy;}));
    check(LV.runs.back().scissor[0]==scene_x_edge(25.f)&&LV.runs.back().scissor[2]==scene_x_edge(89.f)-scene_x_edge(25.f));
    render(64);
    check(!SC.valid&&LV.ops.empty()&&LV.setups.empty());
}
std::printf("PASS scene identity feedback %u checks\n",checks);
}
