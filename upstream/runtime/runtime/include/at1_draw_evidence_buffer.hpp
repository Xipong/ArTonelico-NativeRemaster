#pragma once
#include <cstdint>
namespace at1::input {
// Native value storage only. No source, renderer, presentation acceptance or input lease.
// Marker is an opaque caller-owned draw identity (not interpreted by this component).
template<class Value,class Marker>
class DrawEvidenceBuffer {
    Value candidate_{},collected_{};
    Marker marker_{};
    std::uint64_t token_{};
public:
    void begin(const Value&value,Marker marker){candidate_=value;marker_=marker;}
    void clear_candidate(){candidate_={};}
    void collect(const Value&value,std::uint64_t token){collected_=value;token_=token;}
    void clear_collected(){collected_={};token_=0;}
    // Deliberately retain the last opaque marker, matching the original reset.
    void revoke(){clear_candidate();clear_collected();}
    const Value&candidate()const{return candidate_;}
    const Value&collected()const{return collected_;}
    Marker marker()const{return marker_;}
    std::uint64_t token()const{return token_;}
};
}
