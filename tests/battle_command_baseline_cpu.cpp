#include "../native/at1_texture_labels.cpp"
#include <cassert>
#include <iostream>
namespace ps2 { alignas(16) std::uint8_t g_ram[kRamSize]{};bool g_watch_on=false; }
using Canvas=at1::native_ui::Canvas;
std::vector<std::uint8_t> read(const char *p){std::ifstream f(p,std::ios::binary);return {(std::istreambuf_iterator<char>(f)),{}};}
int main(int argc,char**argv){
 using namespace ps2::at1_texture_labels;
 if(argc==3){
  const auto elf=read(argv[1]),catalog=read(argv[2]);assert(elf.size()==9974324&&catalog.size()>116);
  std::memcpy(ps2::g_ram+0x100000,elf.data()+4096,elf.size()-4096);
  std::array<Source,20> sources{};for(unsigned i=0;i<20;++i){sources[i].sprite=0x411c18+i*20;std::memcpy(sources[i].bytes.data(),ps2::g_ram+sources[i].sprite,20);}
  Binding b{};b.sources=sources;b.shared_title_layout=true;
  std::copy_n(catalog.begin()+8,32,b.elf_sha256.begin());std::copy_n(catalog.begin()+40,32,b.profile_sha256.begin());
  std::string error;assert(load_catalog(argv[2],b,error));
 }else{
  Face f;f.em=24;f.ascent=80;f.descent=20;
  for(unsigned i=0;i<161;++i){DenseGlyph g;g.x=0;g.y=-64;g.advance=32*64;g.width=24;g.height=64;
   const auto c=scalar(i);if(c==U'д'||c==U'р')g.height=80;
   if(c==U'Щ'||c==U'щ'||c==U'О'||c==U'С')g.y=-66;
   g.alpha.assign(g.width*g.height,255);f.glyphs.push_back(std::move(g));}
  state.faces.push_back(std::move(f));state.ready=true;
 }
 // A single overlong command edit must not make that command switch to a
 // different atlas. Keep its canonical word at the exact shared profile.
 {
  at1::battle_text::Table words;
  std::array<Label,10> defaults,edited;
  assert(prepare_command_family(words,defaults));
  words.commands[0]=std::u32string(40,U'Ш');
  words.commands[1]=U"Удар";
  assert(prepare_command_family(words,edited));
  for(unsigned i=0;i<10;++i)
   assert((defaults[i].prepared.rgba!=edited[i].prepared.rgba)==(i==1));
  auto saved=edited[0].prepared.rgba;
  auto faces=std::move(state.faces);
  assert(!prepare_command_family(words,edited) && edited[0].prepared.rgba==saved);
  state.faces=std::move(faces);
 }
 prepare_battle_captions();assert(battle.commands_ready);
 // The GPU/material source may become ready after the font was prepared.
 // Re-enter the real owner; no second raster pass, and all ten rows publish.
 {
  namespace bm=at1::battle_materials;
  assert(!std::atomic_load(&bm::materials));
  bm::active=true;
  std::atomic_store(&bm::sources,std::make_shared<const at1::resources::SourceCatalog>());
  prepare_battle_captions();
  const auto published=std::atomic_load(&bm::materials);
  assert(published);
  for(unsigned i=0;i<10;++i)assert(published->find(i) && published->find(i)->rgba==battle.commands[i].prepared.rgba);
  bm::active=false;
  std::atomic_store(&bm::materials,std::shared_ptr<const bm::Materials>{});
  std::atomic_store(&bm::sources,std::shared_ptr<const at1::resources::SourceCatalog>{});
 }
 for(unsigned i=0;i<10;++i){
  Label l;l.text=at1::battle_commands::captions[i];l.preferred=l.minimum=24;l.width=256;l.height=40;l.align=1;
  Canvas source;int baseline=-1;assert(outline_a(l,state.faces,source,&baseline,CaptionStyle::command));
  const int stride=int(source.width)*4,rows=int(source.height)*4;int top=rows,bottom=-1;
  for(int y=0;y<rows;++y)for(int x=0;x<stride;++x)if(source.rgba[y*stride+x]>>24){top=std::min(top,y);bottom=std::max(bottom,y);}
  const int h=((bottom-top+1)*17+23)/24,old_y=(92-h)/2,new_y=66-((baseline-top)*17+12)/24,shift=new_y-old_y;
  auto render=[&](std::u32string_view text,Canvas&c){assert(text==l.text);c=source;return true;};
  Canvas old;assert(at1::battle_commands::prepare(i,render,old));
  const auto&now=battle.commands[i].prepared;
  assert(now.width==91&&now.height==23&&now.raster_scale==4&&at1::native_ui::valid(now));
  // Each rounded baseline is within half a dense pixel of the fixed bearing.
  assert(std::abs(new_y*24+17*(baseline-top)-66*24)<=12);
  for(int y=0;y<92;++y)for(int x=0;x<364;++x){
   const int old_row=y-shift;const auto expected=old_row>=0&&old_row<92?old.rgba[old_row*364+x]:0;
   assert(now.rgba[y*364+x]==expected);
   if(now.rgba[y*364+x]>>24)assert(x>=2&&x<362&&y>=2&&y<90);
  }
  Canvas untouched;untouched.width=42;untouched.rgba={123};
  for(int bad:{-2,0,top,rows,rows+1}){assert(!at1::battle_commands::prepare(i,render,untouched,bad));assert(untouched.width==42&&untouched.rgba==std::vector<std::uint32_t>{123});}
  std::cout<<i<<" baseline_24ths="<<new_y*24+17*(baseline-top)<<" shift_dense="<<shift<<'\n';
 }
 std::cout<<"PASS actual production font preparation, ten common bearing baselines, exact Y-only translation, bounds/fallback\n";
 // Internal heading rectangles are authored independently of the immutable
 // 83x40 texture slot. Moving the lower row must not move the upper row.
 Canvas headings,shifted;
 const at1::ui_layout::Headings defaults{83,20,68,20,0,20}, moved{83,20,68,20,8,20};
 assert(paint_battle_headings(U"Рейватель",U"Команды",headings,defaults));
 assert(paint_battle_headings(U"Рейватель",U"Команды",shifted,moved));
 assert(shifted.width==83 && shifted.height==40 && shifted.raster_scale==4);
 for(int y=0;y<160;++y)for(int x=0;x<332;++x) {
  const auto expected=y<80 ? headings.rgba[y*332+x] : x>=32 ? headings.rgba[y*332+x-32] : 0;
  assert(shifted.rgba[y*332+x]==expected);
 }
 auto invalid=defaults;invalid.bottom_y=19;
 const auto before=shifted.rgba;
 assert(!paint_battle_headings(U"Рейватель",U"Команды",shifted,invalid) && shifted.rgba==before);
 std::cout<<"PASS independent authored heading rows, source slot preserved and overlap refused\n";
 return 0;
}
