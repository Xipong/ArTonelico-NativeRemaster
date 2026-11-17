#define main baseline_fixture_main
#include "battle_command_baseline_cpu.cpp"
#undef main
int main(int argc,char **argv) {
 baseline_fixture_main(argc,argv);
 using namespace ps2::at1_texture_labels;
 for(unsigned i=0;i<10;++i) {
  Label l;l.text=at1::battle_commands::captions[i];l.preferred=l.minimum=24;l.width=256;l.height=40;l.align=1;
  Canvas source,menu,explicit_menu;int baseline=-1;
  assert(outline_a(l,state.faces,source,&baseline,true));
  assert(outline_a(l,state.faces,menu));
  assert(outline_a(l,state.faces,explicit_menu,nullptr,false));
  assert(menu.rgba==explicit_menu.rgba); // default remains the menu profile
  assert(menu.rgba!=source.rgba);
  unsigned body=0,rim=0;
  for(auto p:source.rgba)if(p>>24) {
   const unsigned r=p&255,g=p>>8&255,b=p>>16&255,a=p>>24;
   assert(r==g&&b>=r&&r>=81&&b<=255&&a<=128);
   body+=p==0x80785151u;rim+=p==0x58ffffffu;
  }
  assert(body>0&&rim>0);
  for(auto p:battle.commands[i].prepared.rgba)if(p>>24) {
   assert((p&255)==(p>>8&255));assert((p>>16&255)>=(p&255));
  }
 }
 // Missing glyph rejects the whole optional family, not a partially restyled UI.
 battle={};state.faces[0].glyphs.clear();prepare_battle_captions();assert(!battle.commands_ready);
 std::cout<<"PASS isolated command palette, all ten flat bodies/translucent white rims, unchanged default menu and family fallback\n";
}
