#include "at1_model_aux_lifetime.hpp"
#include <cassert>
#include <vector>
using namespace at1::model_aux;
std::vector<std::uint8_t> ram(32u<<20);
void w(unsigned p,unsigned v){std::memcpy(ram.data()+p,&v,4);}
constexpr unsigned B=0x1300000;
constexpr Identity id{B,0x1200000,1,1};
constexpr std::array<unsigned,5> pcs{0x150c48,0x150fa8,0x150fc0,0x151080,0x1510b0},sizes{0x3b30,16,16,0xea0,0x4e0};
std::array<Range,5> ranges(unsigned base=0x1690000){std::array<Range,5>a{};for(unsigned i=0;i<5;++i){a[i]={base,sizes[i]};base+=sizes[i];}return a;}
void layout(Identity who,std::array<Range,5>a){const auto o=who.object;w(o+76,who.model);w(o+88,1);w(o+96,1);w(o+100,who.model+0x240);w(o+104,a[0].base);w(o+128,1);w(o+132,a[1].base);w(o+136,a[2].base);w(a[1].base,a[3].base);w(a[2].base,a[4].base);}
Ticket collect(Ledger&l,Identity who=id,unsigned base=0x1690000){auto ticket=l.begin(who);assert(ticket);auto a=ranges(base);for(unsigned i=0;i<5;++i)assert(l.allocation(*ticket,pcs[i],16,a[i]));layout(who,a);return *ticket;}
void ready(Ledger&l){assert(l.bind(B,{0x1500000,0x190000},1));auto ticket=collect(l);assert(l.complete(ticket,ram));}
int main(){Ledger l;ready(l);auto first=*l.lookup(id,ram);
 for(auto offset:{76u,88u,96u,100u,104u,128u,132u,136u}){ready(l);w(B+offset,0);assert(!l.lookup(id,ram));}
 ready(l);w(ranges()[1].base,0);assert(!l.lookup(id,ram));
 ready(l);w(ranges()[2].base,0);assert(!l.lookup(id,ram));
 for(auto a:ranges()){ready(l);l.freed(a.base+a.size-1);assert(!l.lookup(id,ram));}
 ready(l);l.freed(0x1500000);assert(!l.lookup(id,ram));
 ready(l);l.freed(0x1200000+17455);assert(!l.lookup(id,ram));
 ready(l);l.freed(0x1000);assert(l.lookup(id,ram));l.retire(B);assert(!l.lookup(id,ram));
 ready(l);assert(l.lookup(id,ram)->generation>first.generation);
 assert(l.bind(B,{0x1500000,0x190000},1));auto pending=l.begin(id);assert(pending);l.freed(0x1000);assert(!l.allocation(*pending,pcs[0],16,ranges()[0]));
 for(unsigned bad=0;bad<5;++bad){assert(l.bind(B,{0x1500000,0x190000},1));auto ticket=l.begin(id);assert(ticket);auto a=ranges();for(unsigned i=0;i<bad;++i)assert(l.allocation(*ticket,pcs[i],16,a[i]));assert(!l.allocation(*ticket,pcs[bad]+4,16,a[bad]));assert(!l.complete(*ticket,ram));}
 ready(l);std::optional<Ticket> ticket;Identity other{B+608,0x1210000,2,1};ticket=l.begin(other);assert(ticket);assert(!l.allocation(*ticket,pcs[0],16,ranges()[0]));assert(l.lookup(id,ram));
 ticket=l.begin(other);assert(ticket);auto a=ranges(0x16b0000);for(unsigned i=0;i<5;++i)assert(l.allocation(*ticket,pcs[i],16,a[i]));layout(other,a);assert(l.complete(*ticket,ram));assert(l.lookup(id,ram)&&l.lookup(other,ram));l.retire(B);assert(l.lookup(other,ram));
 assert(!l.lookup({other.object,other.model,3,1},ram));assert(!l.lookup({other.object,other.model,2,2},ram));
 for(unsigned base:{0u,1u,0x1ffffffu,0x1500000u,0x1200000u,B}){assert(l.bind(B,{0x1500000,0x190000},1));auto ticket=l.begin(id);assert(ticket);assert(!l.allocation(*ticket,pcs[0],16,{base,sizes[0]}));}
 assert(l.bind(B,{0x1500000,0x190000},1));auto completed=collect(l);w(B+96,0);assert(!l.complete(completed,ram));
 // A repeated identical Identity is a new collection, never an old callback ticket.
 assert(l.bind(B,{0x1500000,0x190000},1));auto old=l.begin(id);assert(old);auto fresh=l.begin(id);assert(fresh&&fresh->generation!=old->generation);
 assert(!l.allocation(*old,pcs[0],16,ranges()[0]));assert(!l.complete(*old,ram));
 for(unsigned i=0;i<5;++i)assert(l.allocation(*fresh,pcs[i],16,ranges()[i]));layout(id,ranges());assert(l.complete(*fresh,ram));
 assert(!l.complete(*old,ram));assert(l.lookup(id,ram));
 l.clear();assert(l.bind(B,{0x1500000,0x190000},1));auto rebound=l.begin(id);assert(rebound&&rebound->generation!=fresh->generation);assert(!l.allocation(*fresh,pcs[0],16,ranges()[0]));
}
