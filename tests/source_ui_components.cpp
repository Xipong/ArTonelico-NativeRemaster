#include "at1_source_ui.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <limits>
#include <vector>
using namespace ps2::at1_source_ui;
static std::vector<std::uint8_t> ram(16384);
static void w16(unsigned p,unsigned v){ram.at(p)=v;ram.at(p+1)=v>>8;}
static void w32(unsigned p,unsigned v){w16(p,v);w16(p+2,v>>16);}
static unsigned r16(unsigned p){return ram.at(p)|(unsigned(ram.at(p+1))<<8);}
static unsigned r32(unsigned p){return r16(p)|(r16(p+2)<<16);}
// Frozen legacy predicates from the migrated owners. Deliberately independent
// of the component implementation; tests are restricted to their valid object spans.
static bool legacy_selector(unsigned w,const SelectorSpec &s){
 if(r16(w+1024)!=s.rows||r16(w+1026)!=s.columns||r16(w+1028)!=0||r16(w+1030)>=s.rows||(r16(w+1036)&s.flags_mask)!=s.flags_value)return false;
 if(s.enabled_cells)for(unsigned i=0;i<s.rows;++i)if((ram[w+i]&3)!=3)return false;
 return true;
}
static bool legacy_popup(unsigned p,const PopupSpec&s){
 if(r32(p)!=s.resource||r32(p+12)!=s.selector.rows||r32(p+16)!=s.selector.columns||r32(p+24)!=s.records||(s.mode&&r32(p+20)!=*s.mode)||!legacy_selector(p+28,s.selector))return false;
 for(unsigned i=0;i<s.labels.size();++i)if(r16(s.records+8*i)!=3||r16(s.records+8*i+2)!=3||r32(s.records+8*i+4)!=s.labels[i])return false;
 return true;
}
static void selector_fixture(unsigned w,const SelectorSpec&s){
 std::fill(ram.begin(),ram.end(),0);w16(w+1024,s.rows);w16(w+1026,s.columns);w16(w+1036,s.flags_value);
 for(unsigned i=0;i<s.rows*s.columns;++i)ram[w+i]=3;
}
int main(){unsigned cases=0;constexpr unsigned P=1024,W=P+28,R=4096;
 for(unsigned count:{2u,3u,4u}){
  const SelectorSpec spec{count,1,0x700,0x300,true,true};selector_fixture(W,spec);
  for(unsigned row=0;row<count;++row){w16(W+1030,row);auto value=observe_selector(ram,W,spec);assert(value&&value->row==row&&value->column==0&&value->cell==row);++cases;}
  w16(W+1030,0);
  for(unsigned i=0;i<1040;++i)for(unsigned bit=0;bit<8;++bit){ram[W+i]^=1u<<bit;assert(bool(observe_selector(ram,W,spec))==legacy_selector(W,spec));ram[W+i]^=1u<<bit;++cases;}
 }
 constexpr std::array<std::uint32_t,7> extra{6000,6010,6020,6030,6040,6050,6060};
 constexpr std::array<std::uint32_t,3> labels{6000,6010,6020};
 for(bool strict:{false,true}){
  PopupSpec spec{strict?0x417c30u:0x895e30u,R,{strict?3u:7u,1,0x700,0x700,true,strict},strict?std::optional<std::uint32_t>(0):std::nullopt,strict?std::span<const std::uint32_t>(labels):std::span<const std::uint32_t>(extra)};
  selector_fixture(W,spec.selector);w32(P,spec.resource);w32(P+12,spec.selector.rows);w32(P+16,1);w32(P+24,R);
  for(unsigned i=0;i<spec.labels.size();++i){w16(R+8*i,3);w16(R+8*i+2,3);w32(R+8*i+4,spec.labels[i]);}
  for(unsigned row=0;row<spec.labels.size();++row){w16(W+1030,row);auto value=observe_popup(ram,P,spec);assert(value&&value->selection.row==row&&value->selected_label==spec.labels[row]);++cases;}w16(W+1030,0);
  for(unsigned start:{P,R}){const unsigned n=start==P?1080:spec.labels.size()*8;for(unsigned i=0;i<n;++i)for(unsigned bit=0;bit<8;++bit){ram[start+i]^=1u<<bit;assert(bool(observe_popup(ram,P,spec))==legacy_popup(P,spec));ram[start+i]^=1u<<bit;++cases;}}
  for(unsigned n=0;n<1080;++n){assert(!observe_popup(std::span<const std::uint8_t>(ram).subspan(P,n),0,spec));++cases;}
 }
 SelectorSpec spec{3,1};selector_fixture(W,spec);assert(observe_selector(ram,W,spec));
 for(unsigned address:{16384u,16300u,std::numeric_limits<unsigned>::max()})assert(!observe_selector(ram,address,spec));
 for(auto bad:std::array<SelectorSpec,5>{{{0,1},{1,0},{65536,1},{1025,1},{65535,65535}}})assert(!observe_selector(ram,W,bad));
 PopupSpec bad{0,R,spec,0,labels};assert(!observe_popup(ram,std::numeric_limits<unsigned>::max(),bad));
 std::cout<<"source UI equivalence PASS "<<cases<<" cases\n";
}
