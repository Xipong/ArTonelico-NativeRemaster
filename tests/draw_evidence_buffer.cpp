#include "at1_draw_evidence_buffer.hpp"
#include <cassert>
#include <array>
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
struct FrameMarker {std::uint32_t stack{};std::uint64_t token{};bool operator==(const FrameMarker&)const=default;};
struct FrameLegacy {Value candidate{},collected{};FrameMarker marker{};std::uint64_t token{};};
using FrameBuffer=at1::input::DrawEvidenceBuffer<Value,FrameMarker>;
static unsigned frame_checks;
static void frame_walk(FrameBuffer now,FrameLegacy old,unsigned depth){
    assert(now.candidate()==old.candidate&&now.collected()==old.collected&&now.marker()==old.marker&&now.token()==old.token);++frame_checks;
    if(!depth)return;
    for(unsigned event=0;event<7;++event){auto n=now;auto o=old;
        switch(event){
        case 0:n.begin({1,3},{17,44});o.candidate={1,3};o.marker={17,44};break;
        case 1:n.begin({2,4},{UINT32_MAX,UINT64_MAX});o.candidate={2,4};o.marker={UINT32_MAX,UINT64_MAX};break;
        case 2:n.clear_candidate();o.candidate={};break; // Source revoke does NOT clear collected.
        case 3:n.collect({1,3},44);o.collected={1,3};o.token=44;break;
        case 4:n.collect({2,4},UINT64_MAX);o.collected={2,4};o.token=UINT64_MAX;break;
        case 5:n.clear_collected();o.collected={};o.token=0;break;
        case 6:n.begin({},{});o.candidate={};o.marker={};break;
        }frame_walk(n,o,depth-1);
    }
}
int main(){walk({}, {},6);assert(checks==299593);frame_walk({}, {},6);assert(frame_checks==137257);
    Buffer b;b.begin({1,3},123);b.collect({2,4},7);b.clear_collected();assert(b.candidate()==(Value{1,3})&&b.marker()==123);b.revoke();assert(b.marker()==123&&b.token()==0&&b.candidate()==Value{});
    // The generic marker is not constrained to an emulated stack or address width.
    at1::input::DrawEvidenceBuffer<Value,std::uint64_t> wide;wide.begin({3,1},UINT64_MAX);wide.revoke();assert(wide.marker()==UINT64_MAX);
    // Independent owners cannot clear or overwrite one another's evidence.
    std::array<Buffer,4> owners;
    for(unsigned i=0;i<owners.size();++i){owners[i].begin({i+1,i},100+i);owners[i].collect({i+1,i},200+i);}
    for(unsigned victim=0;victim<owners.size();++victim){auto isolated=owners;isolated[victim].revoke();
        for(unsigned i=0;i<owners.size();++i){assert(isolated[i].marker()==100+i);
            if(i==victim){assert(isolated[i].token()==0&&isolated[i].candidate()==Value{}&&isolated[i].collected()==Value{});}
            else{assert(isolated[i].candidate()==owners[i].candidate()&&isolated[i].collected()==owners[i].collected()&&isolated[i].token()==owners[i].token());}
        }
    }
    at1::input::DrawEvidenceBuffer<Value,std::uint8_t> markerless;markerless.begin({9,1},0);markerless.collect({9,1},7);markerless.clear_candidate();assert(markerless.collected()==(Value{9,1})&&markerless.token()==7&&markerless.marker()==0);
    // Gallery and Grathnode retain distinct frame markers and collection lifetimes.
    std::array<FrameBuffer,2> framed;
    for(unsigned i=0;i<2;++i){framed[i].begin({i+3,i},{70+i,UINT64_MAX-i});framed[i].collect({i+3,i},90+i);}
    for(unsigned victim=0;victim<2;++victim){auto isolated=framed;isolated[victim].clear_candidate();
        for(unsigned i=0;i<2;++i){assert(isolated[i].marker()==framed[i].marker());assert(isolated[i].collected()==framed[i].collected());assert(isolated[i].token()==framed[i].token());
            assert(isolated[i].candidate()==(i==victim?Value{}:framed[i].candidate()));}
        isolated[victim].clear_collected();assert(isolated[victim].marker()==framed[victim].marker());
        assert(isolated[1-victim].collected()==framed[1-victim].collected());
    }
    std::cout<<"draw evidence parity PASS: "<<checks<<" observations\n";
}
