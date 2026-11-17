#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace at1::model_transport {
constexpr std::size_t max_tags=256, max_snapshot_bytes=128u<<10;
struct Tag {
    std::uint32_t address{};
    std::array<std::uint32_t,4> words{};
    bool operator==(const Tag&) const = default;
};
// Immutable after capture from the caller's perspective. No ownership claim:
// source authorization must separately establish every referenced job/resource.
class Snapshot {
public:
    bool capture(std::span<const std::uint8_t> ram,std::uint32_t tadr) noexcept {
        valid_=false;count_=bytes_=0;
        if(ram.size()!=(32u<<20))return false;
        std::array<std::uint32_t,2> stack{};unsigned depth=0;auto pc=tadr;
        for(std::size_t i=0;i<max_tags;++i) {
            if(pc<16 || (pc&15) || !range(ram,pc,16))return false;
            Tag t{pc,{}};std::memcpy(t.words.data(),ram.data()+pc,16);
            if(t.words[1]&0x80000000u)return false; // No SPR or aliases.
            const auto n=(t.words[0]&65535u)*16u,kind=(t.words[0]>>28)&7u;
            const auto address=t.words[1]&0x7ffffff0u;
            std::uint32_t data=pc+16;bool end=false;
            switch(kind){
            case 0:data=address;pc+=16;end=true;break;
            case 1:pc=data+n;break;
            case 2:pc=address;break;
            case 3:case 4:data=address;pc+=16;break;
            case 5:if(depth==stack.size())return false;stack[depth++]=data+n;pc=address;break;
            case 6:if(depth)pc=stack[--depth];else end=true;break;
            default:end=true;break;
            }
            if(!range(ram,data,n) || bytes_+16u>max_snapshot_bytes || n>max_snapshot_bytes-bytes_-16u)return false;
            tags_[i]=t;payloads_[i]={data,static_cast<std::uint32_t>(bytes_),n};
            if(n)std::memcpy(data_.data()+bytes_,ram.data()+data,n);
            bytes_+=n+16; // Account for tag storage too; unused gaps stay private.
            count_=i+1;
            if(end){valid_=true;return true;}
        }
        return false;
    }
    bool valid() const noexcept{return valid_;}
    std::size_t count() const noexcept{return valid_?count_:0;}
    std::size_t size() const noexcept{return valid_?bytes_:0;}
    const Tag& tag(std::size_t i) const noexcept{return tags_[i];}
    std::uint32_t payload_address(std::size_t i) const noexcept{return payloads_[i].address;}
    std::span<const std::uint8_t> payload(std::size_t i) const noexcept{
        const auto&p=payloads_[i];return {data_.data()+p.offset,p.size};
    }
private:
    struct Payload{std::uint32_t address{},offset{},size{};};
    static bool range(std::span<const std::uint8_t> ram,std::uint32_t a,std::uint32_t n) noexcept{return a<=ram.size()&&n<=ram.size()-a;}
    std::array<Tag,max_tags> tags_{};
    std::array<Payload,max_tags> payloads_{};
    std::array<std::uint8_t,max_snapshot_bytes> data_{};
    std::size_t count_{},bytes_{};bool valid_{};
};
}
