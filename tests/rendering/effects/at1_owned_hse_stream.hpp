#pragma once
// Experimental complete private-source fixture stream. No live GS dispatch.
#include "at1_owned_hse_translation.hpp"
#include <array>
#include <algorithm>
#include <limits>
namespace at1::owned_hse_stream {
using Bytes=owned_hse_translation::Bytes;
using Frame=owned_hse_translation::Frame;
class Pair {
    static constexpr std::size_t limit=1u<<20, count=13, stride=112;
    owned_hse_translation::Pair sprites_;
    Bytes current_;
    std::array<std::size_t,count> offsets_{};
    bool have_=false;
    static std::uint64_t word(const Bytes&b,std::size_t p){std::uint64_t v;std::memcpy(&v,b.data()+p,8);return v;}
    static bool parse(const Bytes&b,std::array<std::size_t,count>&offsets){
        if(b.empty()||b.size()>limit||b.size()%16)return false;
        std::size_t n=0;
        for(std::size_t at=0;at<b.size();){
            const auto lo=word(b,at),hi=word(b,at+8);
            const auto loops=lo&32767,flg=(lo>>58)&3,nreg=((lo>>60)&15)?((lo>>60)&15):16;
            if(flg==3)return false;
            const auto words=flg==0?loops*nreg:flg==1?(loops*nreg+1)/2:loops;
            if(words>(b.size()-at-16)/16)return false;
            // Extract only the source-proven PRE sprite records. Other bytes
            // remain caller-authenticated opaque state, not a general draw validator.
            if(((lo>>46)&1)&&flg==0&&((lo>>47)&7)==6){
                if(lo!=0x60bb400000008001ull||hi!=0xffffffffff434316ull||words!=6||n==count)return false;
                offsets[n++]=at;
            }
            at+=16+std::size_t(words)*16;
        }
        return n==count;
    }
    static bool same_state(const Bytes&a,const Bytes&b,const std::array<std::size_t,count>&offsets){
        if(a.size()!=b.size())return false;
        std::size_t from=0;
        for(auto at:offsets){if(!std::equal(a.begin()+from,a.begin()+at,b.begin()+from))return false;from=at+stride;}
        return std::equal(a.begin()+from,a.end(),b.begin()+from);
    }
public:
    void reset()noexcept{sprites_.reset();current_.clear();have_=false;}
    // Takes bounded owned bytes. Incompatible state/resources retire history;
    // a fresh baseline may recover. Caller must prove identity and time inputs.
    bool push(Frame frame)noexcept{
      try {
        std::array<std::size_t,count> offsets;
        if(!parse(frame.bytes,offsets)){reset();return false;}
        Bytes stream=std::move(frame.bytes);frame.bytes.clear();frame.bytes.reserve(count*stride);
        for(auto at:offsets)frame.bytes.insert(frame.bytes.end(),stream.begin()+at,stream.begin()+at+stride);
        if(!have_||offsets!=offsets_||!same_state(current_,stream,offsets))sprites_.reset();
        const bool ready=sprites_.push(std::move(frame));
        current_=std::move(stream);offsets_=offsets;have_=true;return ready;
      }catch(const std::bad_alloc&){reset();return false;}
    }
    // Never invokes simulation or GS. Complete returned stream is immutable
    // owned output for a separate, state-isolated replay context only.
    bool sample(std::uint64_t time,Bytes&out)const noexcept{
      try {
        Bytes sprites;if(!have_||!sprites_.sample(time,sprites))return false;
        Bytes candidate=current_;
        for(std::size_t i=0;i<count;++i)std::copy_n(sprites.begin()+i*stride,stride,candidate.begin()+offsets_[i]);
        out=std::move(candidate);return true;
      }catch(const std::bad_alloc&){return false;}
    }
};
}
