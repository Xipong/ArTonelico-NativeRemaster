#include "at1_model_resource.hpp"
#include <cassert>
#include <vector>
#include <fstream>
#include <iostream>
#include <string>
using namespace at1::model_resource;
struct FixtureIdentity {static std::optional<Asset> identify(std::span<const std::uint8_t>b){return b.size()==256&&b[0]==42?std::optional(Asset::red):std::nullopt;}};
int main(int argc,char**argv){
 const std::array<std::uint8_t,3> abc{'a','b','c'};const auto h=detail::sha256(abc);constexpr std::array<std::uint8_t,32> expected{0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};assert(h==expected);
 auto hex=[](const auto&digest){std::string out;for(auto b:digest){out+="0123456789abcdef"[b>>4];out+="0123456789abcdef"[b&15];}return out;};
 {std::vector<std::uint8_t> v(0,'a');assert(hex(detail::sha256(v))=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");}
 {std::vector<std::uint8_t> v(55,'a');assert(hex(detail::sha256(v))=="9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");}
 {std::vector<std::uint8_t> v(56,'a');assert(hex(detail::sha256(v))=="b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");}
 {std::vector<std::uint8_t> v(63,'a');assert(hex(detail::sha256(v))=="7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34");}
 {std::vector<std::uint8_t> v(64,'a');assert(hex(detail::sha256(v))=="ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");}
 {std::vector<std::uint8_t> v(65,'a');assert(hex(detail::sha256(v))=="635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");}
 std::vector<std::uint8_t> ram(32u<<20);constexpr unsigned O=0x1000000,C=O+70880,B=0x1200000;
 auto put=[&](unsigned a,unsigned v){std::memcpy(ram.data()+a,&v,4);};auto fields=[&](unsigned object,unsigned base){put(object,base+32);put(object+76,base);put(object+88,1);put(object+596,1);};
 ram[B]=42;ram[B+512]=42;fields(C,B);Epoch ep{O,7};detail::BasicLedger<FixtureIdentity> ledger;assert(ledger.bind(ep));auto t=*ledger.begin(C);assert(!ledger.ready(t,ram));assert(!ledger.lookup(C,ep,ram));
 t=*ledger.begin(C);assert(ledger.loaded(t,B,256,ram));assert(ledger.ready(t,ram));assert(ledger.lookup(C,ep,ram));assert(!ledger.lookup(C,{O,8},ram));
 auto bad=*ledger.begin(C+608);assert(!ledger.loaded(bad,B,256,ram));assert(ledger.lookup(C,ep,ram));
 ledger.retire(C);assert(!ledger.lookup(C,ep,ram));assert(ram[C+596]==1); // Original destructor leaves presence stale.
 auto newer=*ledger.begin(C);assert(newer.generation!=t.generation);assert(!ledger.loaded(t,B,256,ram));assert(!ledger.ready(t,ram));assert(ledger.loaded(newer,B,256,ram));assert(ledger.ready(newer,ram));assert(ledger.lookup(C,ep,ram));
 ledger.freed(B);assert(!ledger.lookup(C,ep,ram));assert(ram[C+596]==1);
 auto failed=*ledger.begin(C);ram[B]=41;assert(!ledger.loaded(failed,B,256,ram));ram[B]=42;assert(!ledger.ready(failed,ram));
 auto inflight=*ledger.begin(C);ledger.freed(0x8000);assert(!ledger.loaded(inflight,B,256,ram));
 auto pending=*ledger.begin(C);assert(ledger.loaded(pending,B,256,ram));ledger.freed(B+128);assert(!ledger.ready(pending,ram));
 auto live=*ledger.begin(C);assert(ledger.loaded(live,B,256,ram));assert(ledger.ready(live,ram));put(C+76,B+16);assert(!ledger.lookup(C,ep,ram));put(C+76,B);put(C,B+1);assert(!ledger.lookup(C,ep,ram));put(C,B+32);
 assert(!ledger.begin(C+1));assert(!ledger.begin(C+4*608));assert(ledger.bind({O,8}));assert(!ledger.ready(live,ram));assert(!ledger.lookup(C,ep,ram));
 auto invalid=*ledger.begin(C);assert(!ledger.loaded(invalid,(32u<<20)-128,256,ram));invalid=*ledger.begin(C);assert(!ledger.loaded(invalid,C,256,ram));invalid=*ledger.begin(C);assert(!ledger.loaded(invalid,B,1048577,ram));assert(!ledger.bind({0xfffffff0,9}));assert(!ledger.begin(C));assert(ledger.bind(ep));ledger.clear();assert(!ledger.begin(C));
 Ledger strict;assert(strict.bind(ep));auto s=*strict.begin(C);assert(!strict.loaded(s,B,256,ram));
 for(int i=1;i<argc;++i){std::ifstream f(argv[i],std::ios::binary);std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(f)),{});assert(b.size()==17456);std::copy(b.begin(),b.end(),ram.begin()+B);fields(C,B);assert(strict.bind(ep));auto token=*strict.begin(C);assert(strict.loaded(token,B,b.size(),ram));assert(strict.ready(token,ram));assert(strict.lookup(C,ep,ram));strict.retire(C);assert(!strict.lookup(C,ep,ram));ram[B]^=1;token=*strict.begin(C);assert(!strict.loaded(token,B,b.size(),ram));std::cout<<"PASS authenticated model identity/lifecycle\n";}
}
