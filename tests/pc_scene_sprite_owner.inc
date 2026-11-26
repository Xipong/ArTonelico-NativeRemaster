int main(){
 unsigned checks=0;
 auto check=[&](bool x){assert(x);++checks;};
 std::uint32_t clear[28]{}, sprite[28]{}, texture[40]{};
 clear[1]=sprite[1]=1;clear[6]=std::bit_cast<unsigned>(640.f);clear[7]=std::bit_cast<unsigned>(448.f);
 sprite[4]=std::bit_cast<unsigned>(12.25f);sprite[5]=std::bit_cast<unsigned>(10.5f);
 sprite[6]=std::bit_cast<unsigned>(7.5f);sprite[7]=std::bit_cast<unsigned>(9.25f);
 texture[10]=639u<<16;texture[11]=447u<<16;
 auto begin=[&](unsigned w=2560,unsigned h=1440){
  SC=Scene{};SD=DeferredScene{};SD2=DeferredScene{};SC.width=w;SC.height=h;SC.logical_w=640;SC.logical_h=448;
  SC.valid=true;SC.gen=std::make_unique<Gen>(Gen{42});SC.fbp=64;SC.fbw=10;SC.fpsm=1;SC.color_pages.set(2);
  account(clear,texture);
 };
 auto display=[](unsigned bp,std::uint64_t frame){return SceneDisplay{bp,10,1,0,0,640,448,0,false,false,frame};};
 for(auto size:{std::pair{2560u,1440u},std::pair{2557u,1439u}}){
  begin(size.first,size.second);check(!scene_picture(display(64,1),true).width); // opening clear not content
  account(sprite,texture);check(SC.sprites==1 && !SC.triangles);
  check(!scene_picture(display(64,1),false).width); // movie/4:3/unknown
  check(!scene_picture(display(64,0),true).width); // no frame identity
  auto p=scene_picture(display(64,1),true);check(p.width==size.first && p.height==size.second && p.sprites==1 && !p.triangles);
  auto overlay=display(64,1);overlay.overlay=true;check(!scene_picture(overlay,true).width);
  auto field=display(64,1);field.halved=true;check(!scene_picture(field,true).width);
  // A real textured sprite uses unchanged admission. Policy is source-bound,
  // not a topology guess; movie false veto remains even for nonempty content.
  texture[0]=2;account(sprite,texture);check(SC.sprites==2);check(!scene_picture(display(64,1),false).width);
  check(scene_picture(display(64,1),true).sprites==2);texture[0]=0;
  for(unsigned field_mask : {2u,3u}) {
   texture[7]=field_mask<<28; // geometric full-screen coverage is not a full clear
   account(clear,texture);check(scene_picture(display(64,2),true).width==size.first);
  }
  texture[7]=1u<<28; // the GS inhibits neither row for mode 1
  account(clear,texture);check(!SC.sprites && !SC.triangles && !scene_picture(display(64,2),true).width);
  texture[7]=0;
  // An existing triangle route remains allowed without the new decision.
  unsigned triangle[28]{};account(triangle,texture);check(scene_picture(display(64,2),false).triangles==1);
  account(clear,texture);check(!scene_picture(display(64,2),false).width); // intentional erase of prior qualification
  SC.canvases=1;check(scene_picture(display(64,3),true).canvases==1); // post-success nonempty canvas seam
  scene_writer(2*8192,2*8192+1);check(!scene_picture(display(64,3),true).width);
 }
 begin();account(sprite,texture);
 check(!scene_picture(display(96,10),true).width); // draw backbuffer; scan previous
 scene_extent(2560,1440,640,448);check(SD.boundary==10 && SD.sprites==1 && SD.non_movie_source);
 check(scene_picture(display(64,11),true).sprites==1);check(!scene_picture(display(64,11),false).width);
 check(!scene_picture(display(64,12),true).width); // source gap
 check(!scene_picture(display(96,11),true).width); // wrong buffer
 scene_writer(2*8192,2*8192+1);check(!scene_picture(display(64,11),true).width);
 begin();account(sprite,texture);scene_picture(display(96,20),false);
 scene_extent(2560,1440,640,448);check(!SD.boundary); // cannot relabel movie by later wide decision
 begin();account(sprite,texture);scene_picture(display(96,30),true);scene_extent(2557,1439,640,448);
 check(!SD.boundary && !SC.valid); // resize cannot inherit older extent
 begin();account(sprite,texture);scene_picture(display(96,40),true);scene_extent(2560,1440,640,448);scene_reset();check(!SD.boundary && !SC.valid);
 // A real pause may seal several new source tokens without any writes. Keep
 // the two proven framebuffer generations, not the last presented picture.
 auto paint_banks=[&]{
  begin();SC.widescreen=true;account(sprite,texture);
  check(scene_picture(display(64,60),true).width==2560 && SC.selection->id==42);
  scene_extent(2560,1440,640,448,true);
  SC.gen=std::make_unique<Gen>(Gen{43});SC.valid=true;SC.fbp=96;SC.fbw=10;SC.fpsm=1;
  SC.color_pages.reset();SC.color_pages.set(3);account(sprite,texture);
  check(scene_picture(display(64,61),true).width==2560 && SC.selection->id==42);
  scene_extent(2560,1440,640,448,true);
 };
 paint_banks();
 for(unsigned n=62;n<72;++n){
  check(scene_picture(display(64,n),true).width==2560 && SC.selection->id==42);
  scene_extent(2560,1440,640,448,true);
 }
 check(scene_picture(display(96,72),true).width==2560 && SC.selection->id==43);
 auto other_format=display(96,73);other_format.psm=0;
 check(scene_picture(other_format,true).width==2560 && SC.selection->id==43); // same CT32/CT24 RGB
 scene_writer(3*8192,3*8192+1);check(!scene_picture(display(96,74),true).width);
 check(scene_picture(display(64,74),true).width==2560 && SC.selection->id==42);
 auto film=display(64,75);check(!scene_picture(film,false).width);
 scene_extent(2560,1440,640,448,true);check(!scene_picture(display(64,76),true).width);
 paint_banks();check(scene_picture(display(96,90),true).width==2560);
 check(!scene_picture(display(64,80),true).width); // rewind revokes both banks
 paint_banks();scene_extent(2557,1439,640,448,true);check(!scene_picture(display(64,72),true).width);
 const auto begin_clear_back_bank=[&]{
  begin();SC.widescreen=true;account(sprite,texture);
  check(scene_picture(display(64,60),true).width==2560);
  scene_extent(2560,1440,640,448,true);
  SC.gen=std::make_unique<Gen>(Gen{43});SC.valid=true;SC.fbp=96;SC.fbw=10;SC.fpsm=1;
  SC.color_pages.reset();SC.color_pages.set(3);account(clear,texture);
  check(scene_picture(display(64,61),true).width==2560 && SC.selection->id==42);
  scene_extent(2560,1440,640,448,true);
  check(SC.prepared_back_bank && SC.valid && SC.gen->id==43 && !SC.selection);
 };
 begin_clear_back_bank();
 for(unsigned n=62;n<72;++n){
  // Some scene draws can arrive before the flip; later draws still target
  // that same initialized bank, so retaining only its color is premature.
  if(n==65 || n==70) account(sprite,texture);
  check(scene_picture(display(64,n),true).width==2560 && SC.selection->id==42);
  scene_extent(2560,1440,640,448,true);
  check(SC.prepared_back_bank && SC.valid && SC.gen->id==43);
 }
 check(scene_picture(display(96,72),true).sprites==2 && SC.selection->id==43);
 // An initialized, untouched RGB target can be a complete wide source even
 // without a detail primitive, once the real scanout selects that bank.
 begin_clear_back_bank();check(scene_picture(display(96,72),true).width==2560 && SC.selection->id==43);
 account(sprite,texture);check(scene_picture(display(96,73),true).width==2560 && SC.selection->id==43);
 begin_clear_back_bank();scene_writer(3*8192,3*8192+1);check(!SC.valid); // write reaches open back bank
 begin_clear_back_bank();account(sprite,texture);check(!scene_picture(display(96,59),true).width); // rewind
 begin_clear_back_bank();account(sprite,texture);check(!scene_picture(display(96,65),false).width); // FMV
 // Drive the real copy command. (2047,416)+(1,0) wraps to X=0 in
 // copy_write. That pixel is in the retained B, although page 301 isn't.
 const auto command=[](unsigned x,unsigned y,unsigned w,unsigned h) {
  return State{(std::uint64_t(0x1180)<<32)|(10ull<<48)|(1ull<<56),
               (std::uint64_t(x)<<32)|(std::uint64_t(y)<<48), (std::uint64_t(h)<<32)|w};
 };
 paint_banks();SD2.fbp=0x1180;SD2.color_pages.reset();SD2.color_pages.set(270);
 local_copy(command(2047,416,1,1));
 check(render_writes.count()==1 && render_writes.test(301) && decode_writes==render_writes);
 check(scene_picture(display(0x1180,72),true).width==2560 && SC.selection->id==43);
 render_writes.reset();decode_writes.reset();
 local_copy(command(2047,416,2,1));
 check(copy_dispatches==4 && render_writes.count()==2 && render_writes.test(270) && render_writes.test(301) && decode_writes==render_writes);
 check(!scene_picture(display(0x1180,73),true).width);
 check(scene_picture(display(64,73),true).width==2560 && SC.selection->id==42);
 render_writes.reset();decode_writes.reset();
 local_copy(command(2047,2047,2,2));
 check(render_writes.count()==4 && render_writes.test(140) && render_writes.test(171) &&
       render_writes.test(258) && render_writes.test(289) && decode_writes==render_writes);
 // Same physical page: the three explicitly typed upper-lane transfers
 // preserve CT24 RGB; CT32, live depth and any other/unknown writes do not.
 constexpr std::uint64_t color=2*8192;
 for(unsigned psm:{0x1bu,0x24u,0x2cu}) {
  begin();account(sprite,texture);
  scene_writer(color,color+8192,psm);
  check(scene_picture(display(64,50),true).sprites==1);
  begin();account(sprite,texture);SC.fpsm=0;
  scene_writer(color,color+8192,psm);
  auto failed=scene_picture(display(64,50),true,true);
  check(!failed.width && failed.detail[2]==psm && failed.detail[4]==0);
  begin();account(sprite,texture);SC.depth=true;SC.zpsm=0x30;SC.depth_pages.set(3);
  scene_writer(color,color+8192,psm);check(SC.valid);
  scene_writer(color+8192,color+8193,psm);check(!SC.valid);
  for(unsigned fb_psm:{0u,1u}) {
   begin();account(sprite,texture);SC.fpsm=fb_psm;
   scene_picture(display(96,60),true);scene_extent(2560,1440,640,448);
   check(SD.boundary==60 && SD.fpsm==fb_psm);
   scene_writer(color,color+8192,psm);
   check((scene_picture(display(64,61),true).width!=0)==(fb_psm==1));
  }
 }
 for(unsigned psm:{0u,1u,2u,0x13u,0x14u,~0u}) {
  begin();account(sprite,texture);
  scene_writer(color,color+8192,psm);check(!SC.valid);
 }
 begin();account(sprite,texture);
 const unsigned upload[8]={64,10,1,12,28,48,70001,66009};
 scene_writer(color,color+8192,upload[2],upload);
 const auto refused=scene_picture(display(64,50),true,true);
 check(!refused.width && std::string(refused.reason)=="local-memory upload");
 const unsigned words[]={0xa0040,0x1c000c,0x300001,70001,66009,0x10a0040};
 check(std::equal(std::begin(words),std::end(words),std::begin(refused.detail)));
 // Retail System writes the same 16x16 color rectangle in both framebanks.
 // The other bank is not invalidated by a conservatively wide byte range.
 auto params = +[](const std::initializer_list<std::uint32_t> &) {return 0u;};
 unsigned ct24[11]={0,10,1,0,0,16,0,256,0,0,24};
 for (const unsigned y : {0u,448u}) {
  begin();account(sprite,texture);ct24[4]=y;
  SC.fbp=y ? 0x1180u : 0u; SC.color_pages.reset(); SC.color_pages.set(SC.fbp/32);
  SD.boundary=49; SD.fbp=y ? 0u : 0x1180u;SD.fbw=10; SD.fpsm=1;
  SD.color_pages.set(SD.fbp/32); SD.gen=std::make_unique<Gen>(Gen{43});
  mirrored.clear();scene_writer(0,SC.fbp*256+8192,1,ct24,params);
  check(SC.valid && SD.boundary==49 && mirrored.size()==1 && mirrored[0].first==42);
  const auto r=mirrored[0].second;
  check(r.x0==0 && r.y0==0 && r.x1==15 && r.y1==15);
  check(scene_picture(display(SC.fbp,50),true).width==2560);
  SC.depth_pages.set(SC.fbp/32);mirrored.clear();
  scene_writer(0,SC.fbp*256+8192,1,ct24,params);
  check(!SC.valid && mirrored.empty());
 }
 begin();account(sprite,texture);SC.fbp=0x1180;SC.color_pages.reset();SC.color_pages.set(0x1180/32);
 scene_picture(display(0,50),true);scene_extent(2560,1440,640,448);
 mirrored.clear();scene_writer(0,0x11a000,1,ct24,params);
 check(SD.boundary==50 && mirrored.size()==1 && mirrored[0].first==42);
 ct24[6]=1;mirrored.clear();scene_writer(0,0x11a000,1,ct24,params);
 check(!SD.boundary && mirrored.empty()); // unsupported partial row
 ct24[6]=0;
 begin();SC.fbp=0x1180;SC.color_pages.reset();SC.color_pages.set(0x1180/32);
 can_mirror=false;scene_writer(0,0x11a000,1,ct24,params);
 check(!SC.valid && mirrored.empty());
 // A stock 40×28 CT24 transfer must not become 1120 extra compute/copy
 // pairs. Keep ordinary patches, then fall back for either owned bank.
 can_mirror=true;scene_submitted();begin();account(sprite,texture);
 SC.fbp=0;SC.color_pages.set();mirrored.clear();
 SD.boundary=49;SD.fbp=0x1180;SD.fbw=10;SD.fpsm=1;SD.color_pages.set(140);
 SD.gen=std::make_unique<Gen>(Gen{43});
 for(unsigned i=0;i!=1120;++i){
  ct24[3]=i%40*16;ct24[4]=i/40*16;
  scene_writer(0,8192,1,ct24,params);
  if(i+1==kSceneCt24MirrorLimit)check(SC.valid && mirrored.size()==kSceneCt24MirrorLimit);
 }
 check(!SC.valid && mirrored.size()==kSceneCt24MirrorLimit);
 ct24[3]=0;ct24[4]=448;
 scene_writer(140*8192,141*8192,1,ct24,params);
 check(!SD.boundary && mirrored.size()==kSceneCt24MirrorLimit);
 scene_submitted();begin();account(sprite,texture);mirrored.clear();
 SC.fbp=0x1180;SC.color_pages.reset();SC.color_pages.set(140);
 scene_writer(140*8192,141*8192,1,ct24,params);
 check(SC.valid && mirrored.size()==1);
 // Pool accounting covers the retained attachment, so cached groups must
 // release their otherwise hidden ownership of other generations' views.
 scene_submitted();LV.retired.clear();
 for(auto &spare:LV.recycled)spare.reset();
 unsigned handles[3]{};
 auto pooled=std::make_unique<Gen>(Gen{777});
 pooled->w=64;pooled->h=48;
 pooled->render_group=&handles[0];pooled->render_gen=9;
 pooled->src_groups[0]={123,9,&handles[1]};
 pooled->src_groups[3]={456,9,&handles[2]};
 LV.retired.push_back(std::move(pooled));
 const auto releases=released_groups;
 scene_submitted();
 check(released_groups==releases+3 && LV.retired.empty());
 check(LV.recycled[0] && LV.recycled[0]->id==777);
 check(!LV.recycled[0]->render_group && !LV.recycled[0]->render_gen);
 for(const auto &source:LV.recycled[0]->src_groups)
  check(!source.group && !source.src && !source.gen);
 scene_submitted();check(released_groups==releases+3);
 std::printf("PASS scene sprite ownership %u checks\n",checks);
}
