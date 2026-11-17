#include "at1_draw_evidence_buffer.hpp"
#include <cassert>
#include <iostream>
struct Value {unsigned id{},phase{};bool operator==(const Value&)const=default;};
struct Legacy {Value candidate{},collected{};unsigned marker{};std::uint64_t token{};};
using Buffer=at1::input::DrawEvidenceBuffer<Value,unsigned>;
static unsigned checks;
static void walk(Buffer now,Legacy old,unsigned depth){
    assert(now.candidate()==old.candidate&&now.collected()==old.collected&&now.marker()==old.marker&&now.token()==old.token);++checks;
    if(!depth)return;
    for(unsigned event=0;event<8;++event){auto n=now;auto o=old;
        switch(event){
        case 0:n.begin({1,3},17);o.candidate={1,3};o.marker=17;break;
        case 1:n.begin({},UINT32_MAX);o.candidate={};o.marker=UINT32_MAX;break;
        case 2:n.clear_candidate();o.candidate={};break;
        case 3:n.collect({1,3},44);o.collected={1,3};o.token=44;break;
        case 4:n.collect({2,4},UINT64_MAX);o.collected={2,4};o.token=UINT64_MAX;break;
        case 5:n.collect({},0);o.collected={};o.token=0;break;
        case 6:n.clear_collected();o.collected={};o.token=0;break;
        case 7:n.revoke();o.collected=o.candidate={};o.token=0;break;
        }walk(n,o,depth-1);
    }
}
int main(){walk({}, {},6);assert(checks==299593);
    Buffer b;b.begin({1,3},123);b.collect({2,4},7);b.clear_collected();assert(b.candidate()==(Value{1,3})&&b.marker()==123);b.revoke();assert(b.marker()==123&&b.token()==0&&b.candidate()==Value{});
    // The generic marker is not constrained to an emulated stack or address width.
    at1::input::DrawEvidenceBuffer<Value,std::uint64_t> wide;wide.begin({3,1},UINT64_MAX);wide.revoke();assert(wide.marker()==UINT64_MAX);
    std::cout<<"draw evidence parity PASS: "<<checks<<" observations\n";
}
