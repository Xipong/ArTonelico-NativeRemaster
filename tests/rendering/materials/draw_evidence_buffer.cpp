#include "at1_draw_evidence_buffer.hpp"
#include <cassert>
#include <array>
#include <iostream>

struct Value {unsigned id{},phase{};bool operator==(const Value&)const=default;};
struct FrameMarker {
    std::uint32_t stack{};
    std::uint64_t token{};
    bool operator==(const FrameMarker&)const=default;
};
using Buffer=at1::input::DrawEvidenceBuffer<Value,FrameMarker>;

int main() {
    Buffer evidence;
    assert(evidence.candidate()==Value{} && evidence.collected()==Value{} && !evidence.token());
    for(unsigned frame=1;frame<=10000;++frame) {
        const Value authored{frame,frame%17},visible{frame-1,(frame+2)%17};
        const FrameMarker marker{frame*16,UINT64_MAX-frame};
        evidence.begin(authored,marker);
        assert(evidence.candidate()==authored && evidence.marker()==marker);
        evidence.collect(visible,frame+100);
        assert(evidence.collected()==visible && evidence.token()==frame+100);
        // A source edit cannot revoke evidence that already reached display.
        evidence.clear_candidate();
        assert(evidence.candidate()==Value{});
        assert(evidence.collected()==visible && evidence.token()==frame+100);
        evidence.begin(authored,marker);
        evidence.clear_collected();
        assert(evidence.collected()==Value{} && !evidence.token());
        assert(evidence.candidate()==authored && evidence.marker()==marker);
        evidence.collect(visible,frame+101);
        evidence.revoke();
        assert(evidence.candidate()==Value{} && evidence.collected()==Value{} && !evidence.token());
        assert(evidence.marker()==marker);
    }
    // Separate UI owners may retire independently while other visible draws
    // remain available to their input consumers.
    std::array<Buffer,4> owners;
    for(unsigned i=0;i<owners.size();++i) {
        owners[i].begin({i+1,i},{100+i,200+i});
        owners[i].collect({i+1,i},300+i);
    }
    owners[2].revoke();
    for(unsigned i=0;i<owners.size();++i) {
        if(i==2) assert(owners[i].candidate()==Value{} && owners[i].collected()==Value{} && !owners[i].token());
        else assert(owners[i].candidate()==(Value{i+1,i}) && owners[i].collected()==(Value{i+1,i}) && owners[i].token()==300+i);
    }
    // The marker is caller data, including a zero marker and the full u64 range.
    at1::input::DrawEvidenceBuffer<Value,std::uint64_t> opaque;
    for(const auto marker:{std::uint64_t(0),UINT64_MAX}) {
        opaque.begin({9,1},marker);opaque.collect({9,1},7);
        opaque.clear_candidate();
        assert(opaque.collected()==(Value{9,1}) && opaque.token()==7 && opaque.marker()==marker);
        opaque.revoke();assert(opaque.marker()==marker);
    }
    std::cout<<"draw evidence lifecycle PASS: source, display and owner isolation\n";
}
