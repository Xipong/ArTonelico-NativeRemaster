#define main baseline_fixture_main
#include "battle_command_baseline_cpu.cpp"
#undef main
int main(int argc,char **argv) {
 baseline_fixture_main(argc,argv);
 using namespace ps2::at1_texture_labels;
 for(unsigned i=0;i<10;++i) {
  Label l;l.text=at1::battle_commands::captions[i];l.preferred=l.minimum=24;l.width=256;l.height=40;l.align=1;
  Canvas source,menu,explicit_menu;int baseline=-1;
  assert(outline_a(l,state.faces,source,&baseline,CaptionStyle::command));
  assert(outline_a(l,state.faces,menu));
  assert(outline_a(l,state.faces,explicit_menu,nullptr,CaptionStyle::menu));
  assert(menu.rgba==explicit_menu.rgba); // default remains the menu profile
  assert(menu.rgba!=source.rgba);
  unsigned body=0,rim=0;
  for(auto p:source.rgba)if(p>>24) {
   const unsigned r=p&255,g=p>>8&255,b=p>>16&255,a=p>>24;
   assert(r==g&&b>=r&&r>=81&&b<=255&&a<=128);
   body+=p==0x80785151u;rim+=p==0x58ffffffu;
  }
  assert(body>0&&rim>0);
  const auto face=std::find_if(state.faces.begin(),state.faces.end(),[](const auto &f){return f.em==24;});
  assert(face!=state.faces.end());
  int raw_width=0,raw_top=100000,raw_bottom=-100000;
  for(char32_t ch:l.text)if(ch!=U' ') {
   const auto *g=glyph(*face,ch);assert(g);
   raw_width+=int(g->width)+3;
   raw_top=std::min(raw_top,g->y);raw_bottom=std::max(raw_bottom,g->y+int(g->height));
  }
  raw_width-=3;
  int left=int(source.width*4),right=-1,top=int(source.height*4),bottom=-1;
  for(int y=0;y<int(source.height*4);++y)for(int x=0;x<int(source.width*4);++x)
   if(source.rgba[std::size_t(y)*source.width*4+x]>>24){left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);}
  assert(right-left+1<=(raw_width*int(at1::battle_commands::ink_width_percent)+99)/100+2*at1::battle_commands::outline_dense);
  assert(bottom-top+1<=raw_bottom-raw_top+2*at1::battle_commands::outline_dense);
  assert(at1::battle_commands::ink_width_percent<100 && at1::battle_commands::outline_dense<11);
  for(auto p:battle.commands[i].prepared.rgba)if(p>>24) {
   assert((p&255)==(p>>8&255));assert((p>>16&255)>=(p&255));
  }
 }
 // Each unrenderable row keeps its complete original sprite.
 battle={};state.faces[0].glyphs.clear();prepare_battle_captions();
 assert(std::all_of(battle.commands.begin(),battle.commands.end(),[](const auto &row) {
     return row.prepared.rgba.empty();
 }));
 std::cout<<"PASS isolated command palette, all ten flat bodies/translucent white rims, unchanged default menu and family fallback\n";
}
