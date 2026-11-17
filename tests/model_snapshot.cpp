#include "at1_model_transport.hpp"
#include <vector>
#include <cassert>
#include <fstream>
#include <iostream>
using namespace at1::model_transport;
int main(int argc,char**argv){
 std::vector<std::uint8_t> ram(32u<<20);auto tag=[&](unsigned a,unsigned w,unsigned b){std::array<unsigned,4> words{w,b,0,0};std::memcpy(ram.data()+a,words.data(),16);};
 Snapshot snapshot;
 for(auto words: {std::array<unsigned,2>{0x20000000,0x1000}, {0x7000ffff,0}, {0x70000000,0x80000000}, {0x50000000,0x1000}, {0x00000002,0x1fffff0}}){tag(0x1000,words[0],words[1]);assert(!snapshot.capture(ram,0x1000));assert(!snapshot.valid()&&!snapshot.count());}
 assert(!snapshot.capture(ram,0x1001));assert(!snapshot.capture(std::span<const std::uint8_t>(ram).first(1024),0x1000));
 // CALL -> referenced payload -> RET -> END, with exact ordered consumption.
 tag(0x1000,0x50000000,0x2000);tag(0x1010,0x70000000,0);tag(0x2000,0x30000002,0x3000);tag(0x2010,0x60000000,0);
 for(unsigned i=0;i<32;++i)ram[0x3000+i]=i;
 assert(snapshot.capture(ram,0x1000)&&snapshot.count()==4&&snapshot.size()==96);
 for(unsigned scenario=0;scenario<6;++scenario){
  Sender sender;assert(sender.prepare({0,7,0x4000,1,0x5000,0x1000},snapshot,true));assert(sender.start(0x1000,0x145,false));
  assert(!sender.tag(snapshot.tag(0)));assert(!sender.tag(snapshot.tag(1)));
  if(scenario==1){auto v=ram[0x3000];ram[0x3000]^=1;assert(sender.payload(0x3000,{ram.data()+0x3000,32}));ram[0x3000]=v;}
  else if(scenario==2)assert(sender.payload(0x3004,{ram.data()+0x3000,32}));
  else if(scenario==3)assert(sender.payload(0x3000,{ram.data()+0x3000,33}));
  else if(scenario==4){assert(!sender.payload(0x3000,{ram.data()+0x3000,16}));assert(sender.tag(snapshot.tag(2)));}
  else if(scenario==5){assert(!sender.payload(0x3000,{ram.data()+0x3000,16}));assert(sender.finish()->kind==Kind::cancel);}
  else {assert(!sender.payload(0x3000,{ram.data()+0x3000,16}));assert(!sender.payload(0x3010,{ram.data()+0x3010,16}));assert(!sender.tag(snapshot.tag(2)));assert(!sender.tag(snapshot.tag(3)));assert(sender.finish()->kind==Kind::end);}
  assert(!sender.pending());
 }
 // Caller recapturing its Snapshot cannot change the Sender's copied bytes.
 {Sender s;assert(s.prepare({0,7,0x4000,1,0x5000,0x1000},snapshot,true));assert(s.start(0x1000,0x145,false));ram[0x3000]^=1;assert(snapshot.capture(ram,0x1000));assert(!s.tag(snapshot.tag(0)));assert(!s.tag(snapshot.tag(1)));assert(s.payload(0x3000,{ram.data()+0x3000,32}));ram[0x3000]^=1;assert(snapshot.capture(ram,0x1000));}
 // An explicitly provided private original RAM snapshot may verify the same
 // parser/consumer; it is neither required nor embedded in public tests.
 for(int i=1;i<argc;++i){std::ifstream f(argv[i],std::ios::binary);std::vector<std::uint8_t> original((std::istreambuf_iterator<char>(f)),{});assert(snapshot.capture(original,0x1503440));Sender s;assert(s.prepare({0,7,0x1300000,1,0x1400000,0x1503440},snapshot,true));assert(s.start(0x1503440,0x145,false));for(std::size_t t=0;t<snapshot.count();++t){assert(!s.tag(snapshot.tag(t)));auto p=snapshot.payload(t);if(!p.empty())assert(!s.payload(snapshot.payload_address(t),p));}assert(s.finish()->kind==Kind::end);std::cout<<"snapshot="<<snapshot.count()<<" tags,"<<snapshot.size()<<" bytes\n";}
}
