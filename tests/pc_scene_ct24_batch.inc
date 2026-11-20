using namespace live;
int main() {
 unsigned checks=0;
 const auto check=[&](bool ok){assert(ok);++checks;};
 const auto begin=[&](unsigned w=2560,unsigned h=1440,bool wide=false){
  scene_mirrors.clear();LV.ops.clear();LV.ct24_mirrors=0;LV.at=7;parameters.clear();allocate_ok=true;
  SC=Scene{};SD=DeferredScene{};SC.width=w;SC.height=h;SC.logical_w=640;SC.logical_h=448;SC.widescreen=wide;
  SC.valid=true;SC.fbp=0;SC.fbw=10;SC.fpsm=1;SC.gen=std::make_unique<Gen>(Gen{1});
  Rect r;r.add(0,0,639,447);SC.color_pages=scene_pages(0,10,1,r);
  SD.boundary=11;SD.fbp=0x1180;SD.fbw=10;SD.fpsm=1;SD.gen=std::make_unique<Gen>(Gen{2});
  SD.color_pages=scene_pages(SD.fbp,10,1,r);
 };
 const auto tile=[](unsigned x,unsigned y,unsigned width=16,unsigned height=16){
  unsigned u[11]={0,10,1,x,y,width,0,width*height,0,0,24};
  scene_writer(0,0x230000,1,u,params);
 };
 for(const bool column:{false,true})for(const bool wide:{false,true})for(unsigned bank:{0u,1u}){
  begin(2557,1439,wide);scene_begin_uploads();
  for(unsigned i=0;i<1120;++i)tile(column?i/28*16:i%40*16,(column?i%28*16:i/40*16)+bank*448);
  check(LV.ops.empty());scene_end_uploads();
  check(SC.valid&&SD.boundary==11&&LV.ops.size()==1&&LV.ct24_mirrors==1);
  const auto &op=LV.ops.front();const auto &p=parameters.at(op.param);
  check(op.after==7&&op.g->id==bank+1&&p[0]==bank*0x1180&&p[1]==10&&p[24]==2);
  check(p[2]==0&&p[3]==0&&p[4]==640&&p[5]==448&&p[23]==unsigned(wide));
 }
 // Every byte in a gap must retain the native image, never be rebuilt from
 // a bounding box in lower-resolution VRAM. Compare exact logical coverage.
 const auto coverage=[](const std::vector<Rect> &regions){
  std::array<bool,64*64> mask{};
  for(const auto &r:regions)for(int y=r.y0;y<=r.y1;++y)for(int x=r.x0;x<=r.x1;++x)mask[y*64+x]=true;
  return mask;
 };
 std::mt19937 rng(0x43543234u);
 for(unsigned trial=0;trial<250;++trial){
  std::vector<Rect> r;
  for(unsigned n=0;n<100;++n){const unsigned x=rng()%64,y=rng()%64;Rect p;p.add(x,y,std::min(x+unsigned(rng()%12),63u),std::min(y+unsigned(rng()%12),63u));r.push_back(p);}
  const auto expected=coverage(r);scene_merge_upload_regions(r);check(coverage(r)==expected);
 }
 begin();scene_begin_uploads();tile(0,0);tile(16,0);tile(0,16);scene_end_uploads();
 check(SC.valid&&LV.ops.size()==2);
 std::vector<Rect> lshape;for(const auto &p:parameters){Rect r;r.add(p[2],p[3],p[2]+p[4]-1,p[3]+p[5]-1);lshape.push_back(r);}
 const auto mask=coverage(lshape);check(mask[0]&&mask[31]&&mask[31*64]&&!mask[31*64+31]);
 // Distinct command boundaries stay distinct, including repeated coordinates.
 begin();scene_begin_uploads();tile(0,0);scene_end_uploads();
 LV.at=9;scene_begin_uploads();tile(0,0);scene_end_uploads();
 check(LV.ops.size()==2&&LV.ops[0].after==7&&LV.ops[1].after==9);
 // Both banks use one operation each, after rebasing their swizzled addresses.
 begin();scene_begin_uploads();for(unsigned y:{0u,448u}){tile(0,y);tile(16,y);}scene_end_uploads();
 check(SC.valid&&SD.boundary==11&&LV.ops.size()==2&&LV.ops[0].g!=LV.ops[1].g);
 // A later unsupported write invalidates only its target; don't allocate
 // speculative work for the now unusable scene while the other bank is valid.
 begin();scene_begin_uploads();tile(0,0);tile(0,448);scene_writer(0,1,0,nullptr,nullptr);scene_end_uploads();
 check(!SC.valid&&SD.boundary==11&&LV.ops.size()==1&&LV.ops[0].g==SD.gen.get());
 begin();SC.depth_pages.set(0);scene_begin_uploads();tile(0,0);scene_end_uploads();check(!SC.valid&&LV.ops.empty());
 begin();scene_begin_uploads();tile(0,0);unsigned partial[11]={0,10,1,0,0,16,1,16,0,0,24};
 scene_writer(0,1,1,partial,params);scene_end_uploads();check(!SC.valid&&LV.ops.empty());
 // Budget final disjoint regions; a full tiled screen above only costs one.
 begin();scene_begin_uploads();for(unsigned i=0;i<33;++i)tile((i%20)*32,(i/20)*32);scene_end_uploads();
 check(!SC.valid&&LV.ops.empty()&&std::string(SC.reason)=="CT24 mirror budget");
 // The submit budget is shared across batches and both buffers.
 begin();LV.ct24_mirrors=kSceneCt24MirrorLimit;scene_begin_uploads();tile(0,0);tile(0,448);scene_end_uploads();
 check(!SC.valid&&!SD.boundary&&LV.ops.empty());
 begin();allocate_ok=false;scene_begin_uploads();tile(0,0);scene_end_uploads();check(!SC.valid&&LV.ops.empty());
 // A downscaled patch that owns no sample needs no operation or budget.
 begin(32,22);LV.ct24_mirrors=kSceneCt24MirrorLimit;scene_begin_uploads();tile(0,0,1,1);scene_end_uploads();
 check(SC.valid&&LV.ops.empty());
 // Bound collection independently of GPU budget; no unbounded tile backlog.
 begin();scene_begin_uploads();for(unsigned i=0;i<=SceneMirrorBatch::capacity;++i)tile(0,0);scene_end_uploads();
 check(!SC.valid&&LV.ops.empty()&&!scene_mirrors.active);
 std::printf("PASS CT24 mirror batches: %u checks, 1120 tiles -> 1 operation; exact coverage and ordered banks\n",checks);
}
