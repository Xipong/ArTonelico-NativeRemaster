int main(){
 unsigned checks=0;
 auto check=[&](bool x){assert(x);++checks;};
 std::uint32_t clear[28]{}, sprite[28]{}, texture[40]{};
 clear[1]=sprite[1]=1;clear[6]=std::bit_cast<unsigned>(640.f);clear[7]=std::bit_cast<unsigned>(448.f);
 sprite[4]=std::bit_cast<unsigned>(12.25f);sprite[5]=std::bit_cast<unsigned>(10.5f);
 sprite[6]=std::bit_cast<unsigned>(7.5f);sprite[7]=std::bit_cast<unsigned>(9.25f);
 texture[10]=639u<<16;texture[11]=447u<<16;
 auto begin=[&](unsigned w=2560,unsigned h=1440){
  SC=Scene{};SD=DeferredScene{};SC.width=w;SC.height=h;SC.logical_w=640;SC.logical_h=448;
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
 std::printf("PASS scene sprite ownership %u checks\n",checks);
}
