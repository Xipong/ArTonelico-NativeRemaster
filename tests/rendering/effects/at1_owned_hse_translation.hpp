#pragma once
// Experimental owned-packet arithmetic only. Not connected to game presentation.
// Caller evidence must come from the source producer, never inferred from pixels.
#include <cstdint>
#include <cstring>
#include <vector>
#include <utility>
#include <new>
namespace at1::owned_hse_translation {
using Bytes=std::vector<std::uint8_t>;
struct Identity {
    std::uint64_t actor_generation{},resource_generation{},camera_generation{};
    std::uint32_t actor{},producer{},subject{},animation{},cel{};
    bool operator==(const Identity&)const=default;
};
struct Frame {
    Identity identity;
    std::uint64_t source_tick{},source_time_ns{},presented_frame{};
    Bytes bytes;
};
class Pair {
    static constexpr std::size_t stride=112,count=13;
    Frame previous_,current_;
    bool have_current_=false,have_pair_=false;
    static std::uint32_t u32(const Bytes&v,std::size_t p){std::uint32_t x;std::memcpy(&x,v.data()+p,4);return x;}
    static std::uint64_t u64(const Bytes&v,std::size_t p){std::uint64_t x;std::memcpy(&x,v.data()+p,8);return x;}
    static bool xy(std::size_t n){return (n>=64&&n<72)||(n>=96&&n<104);}
    static bool valid(const Frame&f){
        const auto&k=f.identity;
        if(!k.actor_generation||!k.resource_generation||!k.camera_generation||!k.actor||k.producer!=0x126328||
           k.subject||k.animation||k.cel||!f.source_tick||!f.source_time_ns||!f.presented_frame||f.bytes.size()!=stride*count)return false;
        for(std::size_t p=0;p<f.bytes.size();p+=stride){
            if(u64(f.bytes,p)!=0x60bb400000008001ull||u64(f.bytes,p+8)!=0xffffffffff434316ull)return false;
            for(auto off:{64u,68u,96u,100u})if(u32(f.bytes,p+off)>65535)return false;
        }
        return true;
    }
    static bool compatible(const Frame&a,const Frame&b){
        if(a.identity!=b.identity||a.source_tick==UINT64_MAX||b.source_tick!=a.source_tick+1||
           b.source_time_ns<=a.source_time_ns||b.source_time_ns-a.source_time_ns>100000000||b.presented_frame<=a.presented_frame)return false;
        for(std::size_t p=0;p<a.bytes.size();++p)if(!xy(p%stride)&&a.bytes[p]!=b.bytes[p])return false;
        const auto dx=std::int64_t(u32(b.bytes,64))-u32(a.bytes,64);
        const auto dy=std::int64_t(u32(b.bytes,68))-u32(a.bytes,68);
        if(dx < -64||dx > 64||dy < -64||dy > 64)return false;
        for(std::size_t p=0;p<a.bytes.size();p+=stride)for(auto off:{64u,68u,96u,100u}){
            const auto d=std::int64_t(u32(b.bytes,p+off))-u32(a.bytes,p+off);
            if(d != ((off==64||off==96)?dx:dy))return false;
        }
        return true;
    }
public:
    void reset()noexcept{previous_={};current_={};have_current_=have_pair_=false;}
    // Takes ownership. Invalid input retires the pair; a discontinuity starts
    // a new baseline, never bridges identities/cameras or skips source ticks.
    bool push(Frame frame){
        if(!valid(frame)){reset();return false;}
        have_pair_=have_current_&&compatible(current_,frame);
        if(have_pair_)previous_=std::move(current_);else previous_={};
        current_=std::move(frame);have_current_=true;return have_pair_;
    }
    // Delayed two-source-frame sampling only. No extrapolation, simulation call,
    // global clock write, GPU state, resource alias or fixed host-refresh ratio.
    bool sample(std::uint64_t source_time_ns,Bytes&out)const noexcept{
      try {
        if(!have_pair_||source_time_ns<previous_.source_time_ns||source_time_ns>current_.source_time_ns)return false;
        const auto t=source_time_ns-previous_.source_time_ns,dt=current_.source_time_ns-previous_.source_time_ns;
        Bytes candidate=previous_.bytes;
        for(std::size_t p=0;p<candidate.size();p+=stride)for(auto off:{64u,68u,96u,100u}){
            const auto a=u32(previous_.bytes,p+off),b=u32(current_.bytes,p+off);
            const auto value=std::uint32_t(std::int64_t(a)+(std::int64_t(b)-a)*std::int64_t(t)/std::int64_t(dt));
            std::memcpy(candidate.data()+p+off,&value,4);
        }
        out=std::move(candidate);return true;
      }catch(const std::bad_alloc&){return false;}
    }
};
}
