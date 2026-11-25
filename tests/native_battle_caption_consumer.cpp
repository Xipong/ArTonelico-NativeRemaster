// Retired direct draw() seam must stay inert with an authenticated ELF/catalog.
// Active production packets are tested by native_scratch_caption_cpu.cpp.
#include "../native/at1_texture_labels.cpp"
#include <cassert>
#include <cstring>
#include <iostream>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected retired draw read16");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected retired draw read32");}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("unexpected retired draw read64");}
}
namespace {
at1::native_ui::Canvas submitted;
bool refuse=false;
bool submit(const at1::native_ui::Canvas &c){submitted=c;return !refuse;}
std::vector<std::uint8_t> file(const char*p){std::ifstream f(p,std::ios::binary);return {(std::istreambuf_iterator<char>(f)),{}};}
template<class T> void put(unsigned a,T v){ps2::store(ps2::g_ram+a,v);}
}
int main(int argc,char**argv){
 assert(argc==4);const auto elf=file(argv[1]),catalog=file(argv[2]);
 assert(elf.size()==9974324 && catalog.size()>116);
 std::memcpy(ps2::g_ram+0x100000,elf.data()+4096,elf.size()-4096);
 using namespace ps2::at1_texture_labels;
 std::array<Source,20> sources{};for(unsigned i=0;i<20;++i){sources[i].sprite=0x411c18+i*20;std::memcpy(sources[i].bytes.data(),ps2::g_ram+sources[i].sprite,20);}
 std::array<std::uint8_t,4> guard{};std::memcpy(guard.data(),ps2::g_ram+0x116588,4);
 const std::array<Guard,1> guards{{{0x116588,guard}}};Binding binding{};binding.global_pointer=0x123456;binding.sources=sources;binding.guards=guards;binding.shared_title_layout=true;
 std::copy_n(catalog.begin()+8,32,binding.elf_sha256.begin());std::copy_n(catalog.begin()+40,32,binding.profile_sha256.begin());
 std::string error;assert(load_catalog(argv[2],binding,error));
 at1::native_ui::install(submit,nullptr);
 const unsigned sp=0x1800000,ctx=0x1700000;ps2::Cpu c{};c.budget=100000;
 c.r[28].d[0]=binding.global_pointer;c.r[23].d[0]=ctx;c.r[29].d[0]=sp;c.r[22].d[0]=1828*16;c.r[30].d[0]=1924*16;
 put(ctx,std::uint32_t(0x1600000));put(ctx+4,std::uint32_t(0x1600000));put(0x56e288,0x3f800000u);put(0x56e28c,0x3f800000u);put(0xa7a778,0x80808080u);
 put(sp+2216,std::uint64_t(0x1163f4));put(sp+2256,std::uint64_t(0x11907c));
 const std::string mode=argv[3];
 if (mode.starts_with("material-")) {
  namespace bm = at1::battle_materials;
  bm::active = mode=="material-ru" || mode=="material-original-edit";
  auto catalog_source=std::make_shared<at1::resources::SourceCatalog>();
  if (const char *atlas_path=std::getenv("AT1_TEST_STOCK_BATTLE_TIM2")) {
   auto bytes=file(atlas_path);
   assert(!bytes.empty());
   catalog_source->assets.push_back({"source:test:checked-retail","fpack/battle.fp",
       "res/TIM/battle/AT_BATTLE.tm2.lzr",11,0,0,std::move(bytes)});
  }
  std::atomic_store(&bm::sources,std::shared_ptr<const at1::resources::SourceCatalog>(catalog_source));
  prepare_battle_captions();
  const auto atlas=at1::battle_glyphs::find_atlas(*catalog_source);
  const auto materials=std::atomic_load(&bm::materials);
  if (bm::active) {
   // Both retail name widgets share these exact sprite records. Exercise the
   // production material selector for T8 and T8H, not just the table index.
   for (const auto widget : {0x4a2da8u, 0x4a2f58u}) {
    const auto names_table=ps2::load<std::uint32_t>(ps2::g_ram+widget);
    assert(names_table==0x49d970);
    for (const auto tex0 : {0x20058f85e1312100ull, 0x20058f85e1b12100ull}) {
     for (const unsigned index : {0u, 6u, 7u, 10u}) {
      const auto *sprite=ps2::g_ram+names_table+20*index;
      const auto uv=[&](unsigned offset){return unsigned(ps2::load<std::uint16_t>(sprite+offset))*16+8;};
      assert(ps2::load<std::uint16_t>(sprite)==785);
      const auto slot=bm::caption(tex0,uv(2),uv(4),uv(6)+16,uv(8)+16);
      assert(slot==(index==10 ? bm::no_caption : bm::names+index));
     }
    }
   }
  }
  if (!bm::active) {
   assert(!materials);std::cout << "0\n";return 0;
  }
  assert(materials);
  if (mode=="material-original-edit") {
   assert(atlas);
   at1::native_ui::Canvas expected;
   assert(at1::battle_glyphs::render_stat(*atlas,U"PH",bm::stats,expected));
   const auto *edited=materials->find(bm::stats);
   assert(edited && edited->raster_scale==expected.raster_scale && edited->rgba==expected.rgba);
   assert(!materials->find(bm::stats+1));
  }
  for (unsigned i=0;i<bm::slots.size();++i) {
   const auto *canvas=materials->find(i);
   if (!canvas) {
    assert(i>=bm::stats || (i>=bm::names && i<bm::headings));
    std::cout << "original\n";
    continue;
   }
   if (i>=bm::stats && canvas->raster_scale==1) {
    assert(atlas);
    const auto &rect=bm::slots[i];
    for (unsigned y=0; y<canvas->height; ++y) for (unsigned x=0; x<canvas->width; ++x)
     assert(canvas->rgba[y*canvas->width+x]==atlas->pixel(rect.x+x,rect.y+y));
   }
   bool opaque=false;std::uint64_t hash=14695981039346656037ull;
   for (auto pixel:canvas->rgba) {
    assert((pixel>>24)<=128);
    opaque|=(pixel>>24)!=0;
    hash=(hash^pixel)*1099511628211ull;
   }
   assert(opaque);std::cout << hash << '\n';
  }
  return 0;
 }
 unsigned count=0;
 for(const auto widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u}){
  const bool command=widget==0x4a39a8;const unsigned n=command?10:8;
  const bool enabled=draw_contract_verified && (mode=="enabled" || mode==(command?"commands":"names"));
  c.r[21].d[0]=widget;put(sp+2272,std::uint64_t(command?0x2ba510:0x2b8d70));put(sp+(command?2312:2296),std::uint64_t(command?0x1cf1d0:0x2b9264));
  for(unsigned i=0;i<n;++i){
   put(widget+8,std::uint16_t(i));c.r[31].d[0]=0;
   const std::vector<std::uint8_t> before(ps2::g_ram,ps2::g_ram+ps2::kRamSize);const auto cpu=c;
   assert(draw(c,binding,0x118b58)==(enabled?1:0));assert(std::memcmp(ps2::g_ram,before.data(),before.size())==0);assert(std::memcmp(&c,&cpu,sizeof c)==0);
   c.r[31].d[0]=0x118b58;const auto resumed=c;assert(draw(c,binding,0x118b58)==(enabled?2:0));assert(std::memcmp(ps2::g_ram,before.data(),before.size())==0);assert(std::memcmp(&c,&resumed,sizeof c)==0);
   if(enabled){assert(submitted.width==(command?91u:64u) && submitted.height==(command?23u:18u));assert(submitted.raster_scale==4);for(auto pixel:submitted.rgba)assert((pixel>>24)<=128);++count;}
  }
  if(enabled){
   put(widget+8,std::uint16_t(n));assert(draw(c,binding,0x118b58)==0);put(widget+8,std::uint16_t(10));assert(draw(c,binding,0x118b58)==0);put(widget+8,std::uint16_t(0));
   assert(draw(c,binding,0x116690)==0);
   ++c.r[28].d[0];assert(draw(c,binding,0x118b58)==0);--c.r[28].d[0];
   at1::native_ui::install(nullptr,nullptr);assert(draw(c,binding,0x118b58)==0);at1::native_ui::install(submit,nullptr);
   put(0xa7a778,0x40808080u);assert(draw(c,binding,0x118b58)==2);for(auto pixel:submitted.rgba)assert((pixel>>24)<=64);put(0xa7a778,0x80808080u);
   refuse=true;assert(draw(c,binding,0x118b58)==0);refuse=false;
   ++ps2::g_ram[widget+4];assert(draw(c,binding,0x118b58)==0);--ps2::g_ram[widget+4];
   ++ps2::g_ram[sp+2272];assert(draw(c,binding,0x118b58)==0);--ps2::g_ram[sp+2272];
   const auto table=command?0x49de30:0x49d970;++ps2::g_ram[table];assert(draw(c,binding,0x118b58)==0);--ps2::g_ram[table];
   ps2::g_watch_on=true;assert(draw(c,binding,0x118b58)==0);ps2::g_watch_on=false;
   c.budget=-1;assert(draw(c,binding,0x118b58)==0);c.budget=100000;
  }
 }
 assert(count==(draw_contract_verified ? (mode=="enabled"?26u:mode=="commands"?10u:mode=="names"?16u:0u) : 0u));std::cout<<"PASS production battle caption draw: "<<count<<" accepted rows, original fallback and no RAM writes\n";
}
