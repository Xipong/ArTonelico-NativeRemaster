// Caption admission and typography use completed native source values.
// The separate caption source oracle validates their original retail writer.
#include "retail_ee_ram.hpp"
#include "../native/at1_texture_labels.cpp"
#include "battle_caption_binding.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include "fixtures/ee_ram_only.hpp"
namespace {
std::vector<std::uint8_t> file(const char*p){std::ifstream f(p,std::ios::binary);return {(std::istreambuf_iterator<char>(f)),{}};}
template<class T> void put(unsigned a,T v){ps2::store(ps2::g_ram+a,v);}
std::vector<std::uint8_t> turn_upload;
bool capture_turn_upload(ps2::Cpu &,unsigned,const ps2::at1_tim2_transfer::Upload &source) {
 turn_upload.assign(source.pixels.begin(),source.pixels.end());
 return true;
}
}
int main(int argc,char**argv){
 assert(argc==4);fixture::load_retail_ram(argv[1]);
 using namespace ps2::at1_texture_labels;
 const auto &binding=at1_texture_label_binding;
 const std::string mode=argv[3];
 std::string error;
 if (mode!="turn-jp" && !load_catalog(argv[2],binding,error)) {
  std::cerr << error << '\n';
  return 1;
 }
 if (mode=="turn-jp" || mode=="turn-ru") {
  const auto original=file(std::getenv("AT1_TEST_TURN_INDEXED_IMAGE"));
  assert(original.size()==128*128);
  namespace manager=ps2::at1_texture_manager;
  namespace transfer=ps2::at1_tim2_transfer;
  constexpr unsigned turn=0xadeae0+810*320,pixels=0x1850000,clut=0x1854000;
  ps2::Cpu cpu{};
  transfer::submit.store(capture_turn_upload);
  const auto publish=[&](unsigned address,unsigned format,const std::vector<std::uint8_t> &input) {
   put(address+8,std::uint16_t(format));
   put(address+22,std::uint16_t(128));
   put(address+24,std::uint16_t(128));
   put(address+96,pixels);
   std::copy(input.begin(),input.end(),ps2::g_ram+pixels);
   transfer::invalidate(address,0);
   manager::ensure(cpu,address,false,0);
   assert(std::equal(input.begin(),input.end(),ps2::g_ram+pixels));
   return turn_upload;
  };
  const auto localized=publish(turn,0x13,original);
  if (mode=="turn-jp") {
   assert(localized==original);
   std::cout << "PASS JP turn queue retains the retail indexed image\n";
   return 0;
  }
  assert(localized.size()==original.size());
  assert(publish(turn-320,0x13,original)==original);
  auto foreign=original;
  ++foreign.back();
  assert(publish(turn,0x13,foreign)==foreign);
  assert(publish(turn,0x1b,original)==localized);
  put(turn+10,std::uint16_t(0));
  put(turn+100,clut);
  const std::vector<std::uint8_t> palette(original.begin(),original.begin()+1024);
  std::copy(palette.begin(),palette.end(),ps2::g_ram+clut);
  manager::ensure(cpu,turn,true,0);
  assert(turn_upload==palette);
  // Compare every pixel with the exact original that feeds the same
  // authored descriptors. The translucent frame and magenta arrow are not ink.
  unsigned boss=0,action=0,boss_white=0,action_pink=0;
  for (unsigned y=0;y<128;++y) for (unsigned x=0;x<128;++x) {
   const unsigned at=y*128+x;
   const bool boss_region=x<10 && y>=48 && y<84 && original[at]<=54;
   const bool action_region=x>=119 && y>=47 && y<94;
   if (boss_region) {
    boss+=localized[at]!=original[at];
    boss_white+=localized[at]==54;
   } else if (action_region) {
    action+=localized[at]!=original[at];
    action_pink+=localized[at]==70;
   } else {
    assert(localized[at]==original[at]);
   }
  }
  assert(boss>100 && action>100 && boss_white>20 && action_pink>20);
  // Pin the reviewed «БОСС» and «ХОД» index masks, including their counters
  // and rotated orientation, when rendered with the authenticated Days One face.
  const auto region=[&](unsigned x,unsigned y,unsigned w,unsigned h) {
   std::vector<std::uint8_t> pixels;
   for (unsigned row=y;row<y+h;++row) {
    const auto first=localized.begin()+row*128+x;
    pixels.insert(pixels.end(),first,first+w);
   }
   return at1::identity::sha256(pixels);
  };
  constexpr at1::identity::Hash boss_label{
   0x7e,0xc4,0x7a,0xfc,0x69,0x76,0x86,0xc3,0x20,0x4f,0x8f,0x8d,0x11,0xbf,0xd6,0xc2,
   0x9e,0x54,0xfc,0xcb,0x9f,0x39,0x0c,0x1e,0x10,0x39,0x90,0xc9,0xb3,0x2d,0x84,0xad
  }, action_label{
   0x51,0xfb,0x28,0xa1,0xf9,0x3e,0x60,0x98,0xd8,0x5a,0xcc,0x24,0x48,0x38,0xfa,0x54,
   0x25,0x91,0xfb,0xe1,0xc0,0x1e,0xe6,0x68,0xdb,0xc3,0x51,0x54,0x7b,0x3c,0x7b,0xdf
  };
  assert(region(0,48,10,36)==boss_label && region(119,47,9,47)==action_label);
  std::cout << "PASS RU turn queue changes only the two glyph regions\n";
  return 0;
 }
 if (mode.starts_with("ring-") || mode.starts_with("resist-")) {
  constexpr unsigned size=256, cell=16, y0=239;
  namespace manager=ps2::at1_texture_manager;
  namespace transfer=ps2::at1_tim2_transfer;
  constexpr unsigned ring=manager::descriptors+789*manager::stride,pixels=0x1850000,clut=0x1858000;
  ps2::Cpu cpu{};
  transfer::submit.store(capture_turn_upload);
  const auto publish=[&](unsigned address,const std::vector<std::uint8_t> &input,std::uint16_t format=0x14) {
   put(address+8,format);put(address+22,std::uint16_t(size));put(address+24,std::uint16_t(size));
   put(address+96,pixels);std::copy(input.begin(),input.end(),ps2::g_ram+pixels);
   transfer::invalidate(address,0);manager::ensure(cpu,address,false,0);
   assert(((ps2::ld64(address+32)>>20)&63)==format);
   assert(std::equal(input.begin(),input.end(),ps2::g_ram+pixels));
   return turn_upload;
  };
  if(mode.starts_with("resist-")) {
   const auto tim=file(std::getenv("AT1_TEST_EFFECT_IMAGE"));
   assert(tim.size()==544+size*size/2);
   const std::vector<std::uint8_t> original(tim.begin()+544,tim.end());
   constexpr unsigned effects=manager::descriptors+814*manager::stride;
   const auto localized=publish(effects,original);
   if(mode!="resist-ru") {
    assert(localized==original);
    std::cout << "PASS " << mode << ": stock resistance effects retained\n";
    return 0;
   }
   assert(localized.size()==original.size() && localized!=original);
   for(auto alias:{0x24,0x2c})assert(publish(effects,original,alias)==localized);
   assert(publish(effects-320,original)==original);
   auto changed=original;changed.back()^=1;assert(publish(effects,changed)==changed);
   put(0x4a1850+14,std::uint16_t(9));assert(publish(effects,original)==original);
   put(0x4a1850+14,std::uint16_t(8));
   put(0x890a28+32*4,0x4a1850u);assert(publish(effects,original)==original);
   put(0x890a28+32*4,0x4a1864u);assert(publish(effects,original)==localized);
   put(effects+10,std::uint16_t(2));put(effects+16,std::uint16_t(16));put(effects+100,clut);
   put(effects+32,std::uint64_t(0));std::copy_n(tim.begin()+20,512,ps2::g_ram+clut);
   auto untouched=localized;
   for(unsigned id:{22,23,24,25,26,27,31,32}) {
    const unsigned sprite=ps2::ld32(0x890a28+4*id),v=ps2::ld16(sprite+4),w=ps2::ld16(sprite+10);
    const unsigned bank=ps2::ld16(sprite+14);
    manager::ensure(cpu,effects,true,bank);
    assert(turn_upload.size()==32 && std::equal(turn_upload.begin(),turn_upload.end(),tim.begin()+20+32*bank));
    unsigned edits=0,body=0;
    for(unsigned y=0;y<ps2::ld16(sprite+12);++y) {
     // Arrow heads widen from 8 to 20 px including the rim, then narrow to a 14 px stem.
     const unsigned row=bank%2 && y<20 ? 19-y : y;
     const unsigned edge=row<7 ? 14+row : row<13 ? 20 : 17;
     for(unsigned x=edge;x<w-edge;++x) {
      const auto at=(v+y)*size+x,shift=(x%2)*4,mask=15u<<shift;
      edits+=((localized[at/2]^original[at/2])&mask)!=0;
      const auto ink=(localized[at/2]>>shift)&15;
      body+=ink && ink!=((original[v*128+4]>>4)&15);
      untouched[at/2]=std::uint8_t((untouched[at/2]&~mask)|(original[at/2]&mask));
     }
    }
    assert(edits>500 && body>200);
   }
   assert(untouched==original);
   if(const auto out=std::getenv("AT1_TEST_EFFECT_OUTPUT")) {
    std::ofstream f(out,std::ios::binary);f.write(reinterpret_cast<const char*>(localized.data()),localized.size());
   }
   std::cout << "PASS resist-ru: eight captions, stock arrow pairs, CLUTs and neighbors\n";
   return 0;
  }
  const auto original=file(std::getenv("AT1_TEST_RING_INDEXED_IMAGE"));
  const auto palette=file(std::getenv("AT1_TEST_RING_PALETTE"));
  assert(original.size()==size*size/2 && palette.size()==7*32);
  const auto localized=publish(ring,original);
  for(auto alias:{0x24,0x2c}) assert(publish(ring,original,alias)==localized);
  if(mode!="ring-ru") {
   assert(localized==original);
   std::cout << "PASS " << mode << ": stock indexed status atlas retained\n";
   return 0;
  }
  assert(localized.size()==original.size());
  assert(publish(ring+320,original)==original);
  auto foreign=original;++foreign.front();assert(publish(ring,foreign)==foreign);
  // The resident sprite table must still identify the authenticated semantic cells.
  put(0x4a1d10u+14,std::uint16_t(1));assert(publish(ring,original)==original);
  put(0x4a1d10u+14,std::uint16_t(2));assert(publish(ring,original)==localized);
  put(ring+10,std::uint16_t(2));put(ring+16,std::uint16_t(7));put(ring+100,clut);
  put(ring+32,std::uint64_t(0));std::copy(palette.begin(),palette.end(),ps2::g_ram+clut);
  for(unsigned bank=0;bank<7;++bank) {
   manager::ensure(cpu,ring,true,bank);
   assert(turn_upload==std::vector<std::uint8_t>(palette.begin()+bank*32,palette.begin()+bank*32+32));
  }
  assert(std::equal(palette.begin(),palette.end(),ps2::g_ram+clut));
  constexpr std::array<unsigned,7> background{1,1,1,13,6,8,4}, foreground{14,15,6,5,5,15,15};
  std::array<unsigned,7> changed{}, ink{};
  const auto index=[](const auto &data,unsigned x,unsigned y) {
   const auto at=y*size+x;return (data[at/2]>>((at&1)*4))&15;
  };
  for(unsigned y=0;y<size;++y) for(unsigned x=0;x<size;++x) {
   const unsigned stock=index(original,x,y),ru=index(localized,x,y);
   assert((stock==0)==(ru==0));
   if(y<y0 || y>=y0+cell || x>=7*cell) assert(ru==stock);
   else {
    const auto i=x/cell;changed[i]+=stock!=ru;ink[i]+=ru==foreground[i];
    // Any original frame/solid background outside our authored interior is retained.
    if((x%cell==0 || x%cell==cell-1 || y==y0 || y==y0+cell-1) && stock==background[i])
     assert(ru==stock);
   }
  }
  for(unsigned i=0;i<changed.size();++i) assert(changed[i]>55 && ink[i]>8);
  if(const auto out=std::getenv("AT1_TEST_RING_OUTPUT")) {
   std::ofstream f(out,std::ios::binary);f.write(reinterpret_cast<const char*>(localized.data()),localized.size());
  }
  std::cout << "PASS ring-ru: all seven semantic cells, unchanged outside ink, stock palette banks\n";
  return 0;
 }
 const unsigned sp=0x1800000,ctx=0x1700000;ps2::Cpu c{};c.budget=100000;
 c.r[28].d[0]=binding.global_pointer;c.r[23].d[0]=ctx;c.r[29].d[0]=sp;c.r[22].d[0]=1828*16;c.r[30].d[0]=1924*16;
 put(0x56e288,0x3f800000u);put(0x56e28c,0x3f800000u);put(0xa7a778,std::uint64_t(0x3f80000080808080ull));
 put(sp+2216,std::uint64_t(0x1163f4));put(sp+2256,std::uint64_t(0x11907c));
 const auto source_draw=[&](unsigned widget,unsigned index,unsigned alpha=128) {
  put(widget+8,std::uint16_t(index));
  const auto table=ps2::load<std::uint32_t>(ps2::g_ram+widget),sprite=table+index*20;
  const auto word=[&](unsigned offset){return ps2::load<std::uint16_t>(ps2::g_ram+sprite+offset);};
  c.r[16].d[0]=ctx;c.r[17].d[0]=sprite;c.r[29].d[0]=sp-96;c.r[21].d[0]=widget;
  put(sp-56,std::uint64_t(widget));put(sp-48,std::uint64_t(0x114a70));put(sp-16,std::uint64_t(0x118b90));
  put(0xa7a778,std::uint64_t(0x3f80000000808080ull)|(std::uint64_t(alpha)<<24));
  ps2::screen_source::Draw draw;draw.count=2;draw.textured=true;draw.blend=true;
  const auto atlas=word(0)==790 ? at1::battle_materials::Atlas::commands :
      word(0)==786 ? at1::battle_materials::Atlas::headings : at1::battle_materials::Atlas::names;
  const auto &sheet=at1::battle_materials::sheets[unsigned(atlas)];
  draw.texture.tex0=(std::uint64_t(sheet.psm)<<20)|(std::uint64_t(sheet.width_bits)<<26)|
      (std::uint64_t(sheet.height_bits)<<30)|(1ull<<34);
  draw.texture.image={0xadeae0+unsigned(word(0))*320,0,0};
  const auto x=std::int64_t(c.r[22].d[0])+std::int16_t(ps2::load<std::uint16_t>(ps2::g_ram+widget+4))*16;
  const auto y=std::int64_t(c.r[30].d[0])+std::int16_t(ps2::load<std::uint16_t>(ps2::g_ram+widget+6))*16;
  auto &a=draw.vertices[0];auto &z=draw.vertices[1];
  a.x=unsigned(x);a.y=unsigned(y);a.z=0x1234;a.rgba=0x808080|(alpha<<24);
  a.u=word(2)*16+8;a.v=word(4)*16+8;z=a;
  z.x+=word(10)*16;z.y+=word(12)*16;z.u=word(6)*16+24;z.v=word(8)*16+24;
  return draw;
 };
 if (mode.starts_with("material-")) {
  namespace bm = at1::battle_materials;
  const bool translated=mode=="material-ru" || mode=="material-original-edit";
  auto catalog_source=std::make_shared<at1::resources::SourceCatalog>();
  if (const char *atlas_path=std::getenv("AT1_TEST_STOCK_BATTLE_TIM2")) {
   auto bytes=file(atlas_path);
   assert(!bytes.empty());
   catalog_source->assets.push_back({"source:test:checked-retail","fpack/battle.fp",
       "res/TIM/battle/AT_BATTLE.tm2.lzr",11,0,0,std::move(bytes)});
  }
  // The actual retail widget path below needs a selected source record. Pixel
  // and CLUT content are exercised independently by the production HUD oracle.
  for(const auto &sheet:bm::sheets) {
   const auto path=std::string(sheet.path)+".lzr";
   if(std::ranges::none_of(catalog_source->assets,[&](const auto &asset){return asset.original_name==path;}))
    catalog_source->assets.push_back({"source:test:selected-asset",std::string(bm::container),path,0,0,0,{}});
  }
  bm::sources.publish(std::shared_ptr<const at1::resources::SourceCatalog>(catalog_source));
  prepare_battle_captions();
  const auto atlas=at1::battle_glyphs::find_atlas(*catalog_source);
  const auto prepared=[](unsigned slot) -> const at1::native_ui::Canvas * {
   const auto &canvas=slot<bm::names ? battle.commands[slot].prepared : slot<bm::headings ?
       battle.names[slot-bm::names].prepared : slot==bm::headings ? battle.headings.prepared : battle.stats[slot-bm::stats].prepared;
   return canvas.caption ? &canvas : nullptr;
  };
  if(!translated) {
   for(unsigned slot=0;slot<bm::slots.size();++slot)assert(!prepared(slot));
   std::cout << "0\n";return 0;
  }
  // The actual retail widgets choose captions before the renderer. Exact
  // source records and raw T8/T8H selectors are preserved in both policies.
  for(const auto widget:{0x4a2da8u,0x4a2f58u}) {
   put(sp+2272,std::uint64_t(0x2b8d70));put(sp+2296,std::uint64_t(0x2b9264));
   for(const auto tex0:{0x20058f85e1312100ull,0x20058f85e1b12100ull})for(unsigned index:{0u,6u,7u,10u}) {
    auto draw=source_draw(widget,index);draw.texture.tex0=tex0;
    bm::battle_resource_served=true;
    const bool ready=index<8 && prepared(bm::names+index);
    assert(draw_source(c,binding,draw)==ready);
    if(!ready)continue;
    const auto expected=bm::original(bm::names+index);
    if(expected) {
     assert(draw.caption && !draw.canvas && draw.caption->original==expected);
     assert(draw.caption->image==prepared(bm::names+index)->caption);
     const auto retained=*draw.caption;
     bm::sources.publish(nullptr);
     assert(retained.original->original_name==expected->original_name && retained.image==draw.caption->image);
     bm::sources.publish(catalog_source);
    } else assert(draw.canvas && !draw.caption);
   }
  }
  put(sp+2272,std::uint64_t(0x2ba510));put(sp+2312,std::uint64_t(0x1cf1d0));
  for(unsigned psm:{0x14u,0x24u,0x2cu})for(unsigned index=0;index<10;++index) {
   auto draw=source_draw(0x4a39a8,index);
   draw.texture.tex0=(draw.texture.tex0&~(63ull<<20))|(std::uint64_t(psm)<<20);
   assert(draw_source(c,binding,draw) && draw.caption && !draw.canvas);
   assert(draw.caption->image==battle.commands[index].prepared.caption);
   const auto held=*draw.caption;
   auto fade=source_draw(0x4a39a8,index,64);
   assert(draw_source(c,binding,fade) && fade.caption && fade.caption->image==held.image);
   assert(fade.vertices[0].rgba==0x40808080u && fade.caption->rect==held.rect);
   auto shifted=source_draw(0x4a39a8,index);++shifted.vertices[0].u;
   assert(!draw_source(c,binding,shifted) && !shifted.caption && !shifted.canvas);
  }
  put(sp+2272,std::uint64_t(0x1e6eb0));
  auto heading=source_draw(0x4a3a38,0);
  assert(draw_source(c,binding,heading) && heading.caption && !heading.canvas);
  // New draws see remounts; an already queued object keeps the old pixels and
  // selected original, without consulting the phase of renderer startup.
  const auto held=*heading.caption;
  bm::sources.publish(nullptr);bm::battle_resource_served=false;
  auto later=source_draw(0x4a3a38,0);
  assert(draw_source(c,binding,later) && later.canvas && !later.caption);
  assert(held.image==later.canvas->caption && held.original->original_name.ends_with("AT_BATTLE2.tm2.lzr"));
  bm::sources.publish(catalog_source);bm::battle_resource_served=true;
  if (mode=="material-original-edit") {
   assert(atlas);
   at1::native_ui::Canvas expected;
   assert(at1::battle_glyphs::render_stat(*atlas,U"PH",bm::stats,expected));
   const auto *edited=prepared(bm::stats);
   assert(edited && edited->raster_scale==expected.raster_scale && std::ranges::equal(edited->pixels(),expected.rgba));
   assert(!prepared(bm::stats+1));
  }
  for (unsigned i=0;i<bm::slots.size();++i) {
   const auto *canvas=prepared(i);
   if (!canvas) {
    assert(i>=bm::stats || (i>=bm::names && i<bm::headings));
    std::cout << "original\n";
    continue;
   }
   if (i>=bm::stats && canvas->raster_scale==1) {
    assert(atlas);
    const auto &rect=bm::slots[i];
    for (unsigned y=0; y<canvas->height; ++y) for (unsigned x=0; x<canvas->width; ++x)
     assert(canvas->pixels()[y*canvas->width+x]==atlas->pixel(rect.x+x,rect.y+y));
   }
   bool opaque=false;std::uint64_t hash=14695981039346656037ull;
   for (auto pixel:canvas->pixels()) {
    assert((pixel>>24)<=128);
    opaque|=(pixel>>24)!=0;
    hash=(hash^pixel)*1099511628211ull;
   }
   assert(opaque);std::cout << hash << '\n';
  }
  return 0;
 }
 unsigned count=0;
 std::memset(ps2::g_spr,0xa5,ps2::kScratchpadSize);
 // Without a delivered original package, the same source owner selects its
 // established area-filtered Canvas policy, independent of renderer startup.
 if (mode=="source-heading") {
  put(sp+2272,std::uint64_t(0x1e6eb0));
  auto draw=source_draw(0x4a3a38,0);
  assert(draw_source(c,binding,draw) && draw.canvas);
  assert(draw.canvas->width==83 && draw.canvas->height==40);
  assert(draw.canvas->raster_scale==4 && at1::native_ui::valid(*draw.canvas));
  assert(draw.canvas->source_paint && draw.canvas->source_paint->opacity==128);
  auto invalid=source_draw(0x4a3a38,0);
  put(sp+2272,std::uint64_t(0x1e6eac));
  assert(!draw_source(c,binding,invalid) && !invalid.canvas);
  std::cout << "PASS native battle heading source without loose resources\n";
  return 0;
 }
 for(const auto widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u}) {
  const bool command=widget==0x4a39a8;const unsigned n=command?10:8;
  const bool enabled=mode=="enabled" || mode==(command?"commands":"names");
  put(sp+2272,std::uint64_t(command?0x2ba510:0x2b8d70));
  put(sp+(command?2312:2296),std::uint64_t(command?0x1cf1d0:0x2b9264));
  for(unsigned i=0;i<n;++i) {
   auto draw=source_draw(widget,i);
   const auto texture=draw.texture;const auto vertices=draw.vertices;
   const std::vector<std::uint8_t> before(ps2::g_ram,ps2::g_ram+ps2::kRamSize);const auto cpu=c;
   assert(draw_source(c,binding,draw)==enabled);
   assert(std::memcmp(ps2::g_ram,before.data(),before.size())==0 && std::memcmp(&c,&cpu,sizeof c)==0);
   assert(std::memcmp(draw.vertices.data(),vertices.data(),sizeof vertices)==0 && draw.texture==texture);
   assert(draw.canvas.has_value()==enabled);
   if(enabled) {
    const auto &canvas=*draw.canvas;
    assert(canvas.width==(command?91u:64u) && canvas.height==(command?23u:18u));
    assert(canvas.raster_scale==4 && at1::native_ui::valid(canvas) && canvas.source_paint);
    assert(canvas.source_paint->depth==0x1234 && canvas.source_paint->opacity==128);
    assert(canvas.caption && canvas.rgba.empty() && !canvas.pixels().empty());
    for(auto pixel:canvas.pixels())assert((pixel>>24)<=128);
    auto half=source_draw(widget,i,64);assert(draw_source(c,binding,half) && half.canvas);
    assert(half.canvas->source_paint->opacity==64 && half.canvas->caption==canvas.caption);
    for(auto pixel:canvas.pixels()) {
     const auto modulated=at1::native_ui::tint_pixel(pixel,half.canvas->tint);
     assert((modulated&0xffffff)==(pixel&0xffffff) && (modulated>>24)==(pixel>>24)/2);
    }
    ++count;
   }
  }
  if(enabled) {
   const auto rejected=[&](auto mutate) {
    auto draw=source_draw(widget,0);mutate(draw);
    assert(!draw_source(c,binding,draw) && !draw.canvas);
   };
   rejected([&](auto &){put(widget+8,std::uint16_t(n));});
   rejected([&](auto &){++c.r[28].d[0];});--c.r[28].d[0];
   rejected([&](auto &draw){draw.texture={};});
   rejected([&](auto &draw){++draw.vertices[1].x;});
   rejected([&](auto &draw){draw.vertices[0].rgba^=1;});
   rejected([&](auto &){++ps2::g_ram[widget+4];});--ps2::g_ram[widget+4];
   rejected([&](auto &){++ps2::g_ram[sp+2272];});--ps2::g_ram[sp+2272];
   const auto table=command?0x49de30:0x49d970;
   rejected([&](auto &){++ps2::g_ram[table];});--ps2::g_ram[table];
   // The author has completed this command before the next CPU timeslice.
   auto completed=source_draw(widget,0);c.budget=-1;
   assert(draw_source(c,binding,completed) && completed.canvas);c.budget=100000;
  }
 }
 assert(std::all_of(ps2::g_spr,ps2::g_spr+ps2::kScratchpadSize,[](auto b){return b==0xa5;}));
 assert(count==(mode=="enabled"?26u:mode=="commands"?10u:mode=="names"?16u:0u));
 std::cout<<"PASS native battle caption source: "<<count<<" admitted rows; explicit paint, immutable pixels, no RAM/scratch writes\n";
}
