int main(){
 for(auto pair:{std::pair{0u,0u},std::pair{7u,8u},std::pair{42u,42u}}){
  lo=pair.first;hi=pair.second;hw::seen=false;handoff();
  assert(hw::seen&&hw::frozen==(hi>lo)&&!hw::requires_mip&&hw::tickets.empty()&&hw::ordinals_valid);
  assert(hw::party_tickets.empty()&&hw::party_ordinals_valid);
 }
 // The producer hands immutable image leases and explicit surface identities
 // to the renderer. A refused named image cannot borrow an address alias.
 const auto image=std::make_shared<const owned_image::Texture>();
 b.images.push_back({{1234,0,0},{},image,0});handoff();
 assert(hw::image_leases.size()==1 && hw::image_leases.front()==image && hw::surface_ids==std::vector<std::uint64_t>{0});
 b.images.front().texture.reset();handoff();
 assert(hw::image_leases.size()==1 && !hw::image_leases.front());
 b.images.front()={{},{},{},5678};handoff();
 assert(hw::image_leases.size()==1 && !hw::image_leases.front() && hw::surface_ids==std::vector<std::uint64_t>{5678});
 b.images.clear();handoff();assert(hw::image_leases.empty() && hw::surface_ids==std::vector<std::uint64_t>{0});
 using at1::hud_packets::Family;
 const std::array<hw::ScenePortrait,2> expected{{
  {0,{48,9,Family::portrait_left,4,0x123456789ull,0x123456789ull,21,8,{640,448,1280,896,13},{91,0,1}}},
  {2,{128,9,Family::portrait_left,4,0x234567890ull,0x234567890ull,21,8,{640,448,1280,896,13},{91,1,1}}}
 }};
 std::copy(expected.begin(),expected.end(),b.portraits.begin());b.portrait_count=expected.size();
 const auto expect_tickets=[&](bool valid){
  hw::seen=false;handoff();
  assert(hw::seen&&hw::frozen==(hi>lo)&&!hw::requires_mip);
  assert(hw::ordinals_valid==valid&&hw::tickets.size()==expected.size());
  for(unsigned i=0;i<expected.size();++i){
   assert(hw::tickets[i].primitive==expected[i].primitive);
   const auto &got=hw::tickets[i].source,&want=expected[i].source;
   assert(got.offset==want.offset&&got.owner==want.owner&&got.family==want.family&&got.reserved==want.reserved);
   assert(got.original==want.original&&got.actual==want.actual&&got.frame==want.frame&&got.epoch==want.epoch);
   assert(got.display==want.display&&got.portrait==want.portrait);
  }
 };
 expect_tickets(true);
 lo=7;hi=8;expect_tickets(true);
 b.portrait_overflow=true;expect_tickets(false);b.portrait_overflow=false;
 expect_tickets(true);b.portrait_count=0;
 const hw::ScenePartySprite expected_party{2,{{91,42,8,{640,448,1280,896,13}},3,true}};
 b.party[0]=expected_party;b.party_count=1;
 const auto expect_party=[&](bool valid){
  assert(hw::party_ordinals_valid==valid&&hw::party_tickets.size()==1);
  const auto &got=hw::party_tickets.front();
  assert(got.primitive==expected_party.primitive&&got.part.ticket==expected_party.part.ticket);
  assert(got.part.ordinal==expected_party.part.ordinal&&got.part.card==expected_party.part.card);
 };
 handoff();expect_party(true);
 b.party_overflow=true;handoff();expect_party(false);b.party_overflow=false;
 b.fringe.present=true;b.fringe.scene.neighbour=2;handoff();assert(hw::fringe==2);
 b.prims[2*kPrimWords+2]=1;handoff();assert(hw::fringe==~0u);b.prims[2*kPrimWords+2]=0;
 b.fringe.present=false;
 for(unsigned i=0;i<4;++i) b.prims[i*kPrimWords+24]=i+1;
 for(auto [before,id]:{std::pair{1u,81u},std::pair{1u,82u},std::pair{4u,99u}}){
  auto& v=b.scene_only.emplace_back();v.before=before;v.shape[24]=id;
 }
 const auto canonical=b.prims.words;
 handoff();assert((hw::sprite_ids==std::vector<unsigned>{1,81,82,2,3,4,99})&&b.prims.words==canonical);
 expect_party(false); // scene-only insertion invalidates canonical party ordinals
 assert(!hw::ordinals_valid);
 b.scene_only.clear();
 handoff();expect_party(true);
 b.any_mip=true;b.setups[0]=2u|16384u;
 const auto tex1=[](bool fixed,unsigned max_level,unsigned mag,unsigned min,unsigned k){
  return 0x80000000u|unsigned(fixed)|(max_level<<1)|(mag<<4)|(min<<5)|(k<<16);
 };
 const auto route=[](unsigned word,bool gs){b.mips[0]=word;hw::seen=false;handoff();assert(hw::seen&&hw::requires_mip==gs);};
 route(tex1(true,6,1,2,0),false); // fixed K=0: uses MMAG even with mip levels and another MMIN
 route(tex1(true,6,1,2,0xfff),false); // signed negative K=-1/16
 route(tex1(true,6,1,2,1),true); // positive LOD can select another level or filter
 route(tex1(false,6,1,4,0),true); // same filter does not make real mip levels equivalent
 route(tex1(false,0,1,5,0),false); // no levels and filter identical on either side of LOD zero
 route(tex1(false,0,1,0,0),true); // different filters, despite no levels
 route(tex1(true,0,0,0,0),true); // producer's MMAG does not match the native setup
 b.mips.pop_back();handoff();assert(hw::requires_mip); // incomplete metadata falls back
 g_pc_scene=false;hw::seen=false;handoff();assert(!hw::seen);
}
