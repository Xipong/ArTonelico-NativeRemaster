#pragma once
// Pure immutable replay preparation; never edits a live GIF stream or submits GPU work.
#include "at1_hse_provisional_ranges.hpp"
#include <vector>
#include <new>
#include <utility>
namespace at1::owned_hse_ordered_replay {
using Bytes=std::vector<std::uint8_t>;
using Submission=std::span<const std::uint8_t>;
inline bool replace(const hse_provisional_ranges::Batch&batch,hse_provisional_ranges::Identity expected,
                    std::span<const Submission> submissions,std::span<const std::uint8_t> replacement,
                    std::vector<Bytes>&out)noexcept{
 constexpr std::size_t stride=112,count=13;
 if(batch.identity!=expected||!expected.actor.epoch||!expected.draw_sequence||!expected.owner||expected.owner>32u*1024u*1024u-1916||(expected.owner&15)||expected.actor.address!=expected.owner+16||batch.count!=count||replacement.size()!=stride*count||submissions.empty()||submissions.size()>128)return false;
 std::size_t total=0;for(auto s:submissions){if(s.empty()||s.size()>8192||(s.size()&15)||s.size()>1048576-total)return false;total+=s.size();}
 auto u32=[](const std::uint8_t*p){std::uint32_t v;std::memcpy(&v,p,4);return v;};
 auto xy=[](std::size_t p){return (p>=64&&p<72)||(p>=96&&p<104);};
 std::int64_t dx=0,dy=0;std::uint64_t previous_submission=0;std::size_t previous_end=0;
 for(std::size_t i=0;i<count;++i){const auto&s=batch.sprites[i];const auto n=s.submission_sequence;
  if(!n||n>submissions.size()||n<previous_submission)return false;
  const auto input=submissions[n-1];const auto offset=s.submission_offset;
  if(s.submission_bytes!=input.size()||offset>input.size()||stride>input.size()-offset||(offset&15)||(n==previous_submission&&offset<previous_end)||std::memcmp(input.data()+offset,s.bytes.data(),stride))return false;
  std::uint64_t tag,regs;std::memcpy(&tag,s.bytes.data(),8);std::memcpy(&regs,s.bytes.data()+8,8);
  if(tag!=0x60bb400000008001ull||regs!=0xffffffffff434316ull)return false;
  const auto*next=replacement.data()+i*stride;
  for(std::size_t p=0;p<stride;++p)if(!xy(p)&&s.bytes[p]!=next[p])return false;
  for(auto p:{64u,68u,96u,100u}){const auto a=u32(s.bytes.data()+p),b=u32(next+p);if(a>65535||b>65535)return false;const auto delta=std::int64_t(b)-a;
   if(i==0&&p==64)dx=delta;if(i==0&&p==68)dy=delta;
   if(delta!=((p==64||p==96)?dx:dy)||delta < -64||delta >64)return false;
  }
  previous_submission=n;previous_end=offset+stride;
 }
 try{std::vector<Bytes> candidate;candidate.reserve(submissions.size());for(auto s:submissions)candidate.emplace_back(s.begin(),s.end());
  for(std::size_t i=0;i<count;++i){const auto&s=batch.sprites[i];std::memcpy(candidate[s.submission_sequence-1].data()+s.submission_offset,replacement.data()+i*stride,stride);}
  out=std::move(candidate);return true;
 }catch(const std::bad_alloc&){return false;}
}
}
