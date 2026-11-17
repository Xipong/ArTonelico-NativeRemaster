#pragma once
// Single-EE-producer staging. Never scene permission or an asynchronous queue.
#include "at1_hse_owner_epoch.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
namespace at1::hse_provisional_ranges {
using Ticket=hse_owner_epoch::Ticket;
enum class SourceKind { other, hse_path3_packet, hse_path3_palette, path1_model };
struct Identity {Ticket actor{};std::uint32_t owner{};std::uint64_t draw_sequence{};friend bool operator==(const Identity&,const Identity&)=default;};
// Positions refer to the source-window-local sequence of all PATH3 submissions,
// not a global frame number or an address-based render-thread lookup.
struct Sprite {std::uint32_t address{};std::array<std::uint8_t,112> bytes{};std::uint64_t submission_sequence{};std::uint32_t submission_offset{},submission_bytes{};};
struct Batch {Identity identity{};std::array<Sprite,64> sprites{};std::size_t count{};};
class Pending {
 Batch batch_{};std::array<bool,64> submitted_{};std::uint64_t last_sequence_{},last_submission_{};std::size_t next_submission_index_{};bool active_{},confirmed_{};
 bool reject() noexcept {cancel();return false;}
 static bool range(std::uint32_t at,std::size_t n) noexcept {return at&&!(at&15)&&at<=32u*1024u*1024u&&n<=32u*1024u*1024u-at;}
public:
 void cancel() noexcept {active_=confirmed_=false;batch_.count=0;submitted_.fill(false);last_submission_=0;next_submission_index_=0;}
 bool begin(Identity id) noexcept {
  if(active_)return reject();
  if(!id.actor.epoch||!id.owner||id.owner>32u*1024u*1024u-1916||id.actor.address!=id.owner+16||!range(id.owner,1916)||!id.draw_sequence||id.draw_sequence<=last_sequence_)return reject();
  last_sequence_=id.draw_sequence;batch_.identity=id;batch_.count=0;submitted_.fill(false);last_submission_=0;next_submission_index_=0;confirmed_=false;active_=true;return true;
 }
 bool append(std::uint32_t at,std::span<const std::uint8_t> bytes) noexcept {
  if(!active_||confirmed_||batch_.count==64||bytes.size()!=112||!range(at,112))return reject();
  std::uint64_t tag,regs;std::memcpy(&tag,bytes.data(),8);std::memcpy(&regs,bytes.data()+8,8);
  if(tag!=0x60bb400000008001ull||regs!=0xffffffffff434316ull)return reject();
  for(std::size_t i=0;i<batch_.count;++i){const auto old=batch_.sprites[i].address;if(!submitted_[i]&&at<old+112&&old<at+112)return reject();}
  auto&s=batch_.sprites[batch_.count++];s={};s.address=at;std::memcpy(s.bytes.data(),bytes.data(),112);return true;
 }
 // Called at the immutable normal PATH3 submission, not on the render thread.
 // State/CLUT bytes outside known ranges are deliberately not claimed.
 bool submit(SourceKind kind,std::uint32_t at,std::span<const std::uint8_t> payload,std::uint64_t submission_sequence) noexcept {
  if(!active_||!submission_sequence||submission_sequence<=last_submission_||kind!=SourceKind::hse_path3_packet||payload.empty()||payload.size()>8192||(payload.size()&15)||!range(at,payload.size()))return reject();
  const auto end=at+payload.size();std::array<bool,64> matched{};
  for(std::size_t i=0;i<batch_.count;++i){const auto&s=batch_.sprites[i];if(submitted_[i]||s.address>=end||at>=s.address+112)continue;
   if(s.address<at||s.address+112>end||std::memcmp(s.bytes.data(),payload.data()+s.address-at,112))return reject();matched[i]=true;
  }
  for(std::size_t i=0;i<batch_.count;++i){const auto&s=batch_.sprites[i];if(!submitted_[i]||s.address>=end||at>=s.address+112)continue;
   bool reused=false;for(std::size_t j=0;j<batch_.count;++j)if(matched[j]&&batch_.sprites[j].address==s.address)reused=true;
   if(!reused)return reject();
  }
  std::size_t next=next_submission_index_;std::uint32_t previous_offset=0;bool first=true;
  for(std::size_t i=0;i<batch_.count;++i)if(matched[i]){const auto offset=batch_.sprites[i].address-at;if(i!=next++||(!first&&offset<=previous_offset))return reject();previous_offset=offset;first=false;}
  for(std::size_t i=0;i<batch_.count;++i)if(matched[i]){submitted_[i]=true;auto&s=batch_.sprites[i];s.submission_sequence=submission_sequence;s.submission_offset=s.address-at;s.submission_bytes=static_cast<std::uint32_t>(payload.size());}
  next_submission_index_=next;last_submission_=submission_sequence;return true;
 }
 // Caller must supply a successful one-shot enclosing-wrapper receipt, never
 // synthesize confirmation from a current-owner lookup or source-kind marker.
 bool confirm(Identity receipt) noexcept {
  if(!active_||confirmed_||receipt!=batch_.identity||batch_.count!=13)return reject();confirmed_=true;return true;
 }
 bool take(Ticket current,Batch&out) noexcept {
  if(!active_||!confirmed_)return false;
  if(current!=batch_.identity.actor)return reject();
  for(std::size_t i=0;i<batch_.count;++i)if(!submitted_[i])return false;
  out=batch_;cancel();return true;
 }
};
}
