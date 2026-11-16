#include "at1_scene_provenance.hpp"
#include <cassert>
#include <iostream>
namespace p=ps2::at1_scene_provenance;
namespace r=ps2::scratch_revision;
int main(){
 std::array<std::uint8_t,p::kBank> stream;stream.fill(0x9b);
 std::array<std::uint8_t,112> packet{};
 const std::uint64_t tag=0x60ab400000008001ull,regs=0xffffffffff535316ull;
 std::memcpy(packet.data(),&tag,8);std::memcpy(packet.data()+8,&regs,8);
 const p::Identity id{1,100,3,0x1a00000,0x1800000,7};
 auto put=[&](unsigned offset){std::copy(packet.begin(),packet.end(),stream.begin()+offset);};
 auto stage=[&](unsigned offset){return p::stage(offset,packet,id);};
 p::configure(false);assert(!stage(256));p::configure(true);
 // A caption-format tag and unrelated raw bytes share the stream unchanged.
 const std::uint64_t caption=0x8400000000008001ull;std::memcpy(stream.data()+1024,&caption,8);
 put(256);put(512);assert(stage(512)&&stage(256));p::Message message;
 assert(p::seal(0,stream,message)&&p::valid_message(message));
 assert(message.count==2&&message.claims[0].offset==256&&message.claims[1].offset==512);
 assert(message.stream==stream);auto owned=message;stream.fill(0);assert(message.stream==owned.stream);
 assert(!p::seal(0,owned.stream,message)); // take-once, no claim resurrection
 // Final 32 bytes must be revision protected, not just first 80.
 for(unsigned byte:{0u,79u,80u,111u}){
  p::configure(true);stream=owned.stream;assert(stage(256));r::written(256+byte,1);
  // Identical byte restore is still a new allocation/write generation (ABA).
  assert(!p::seal(0,stream,message));assert(!p::seal(0,stream,message));
 }
 // Unrelated writes do not invalidate; other bank's owner survives this seal.
 p::configure(true);stream=owned.stream;assert(stage(256)&&stage(p::kBank+256));r::written(1024,16);
 assert(p::seal(0,stream,message)&&message.count==1);const auto first_serial=message.serial;
 assert(p::seal(p::kBank,stream,message)&&message.serial>first_serial&&message.bank==p::kBank);
 // Epoch change/state load and stale bytes fail closed; failures are terminal.
 p::configure(true);assert(stage(256));r::invalidate();assert(!p::seal(0,stream,message));
 assert(stage(256));stream[256+31]^=1;assert(!p::seal(0,stream,message));stream[256+31]^=1;assert(!p::seal(0,stream,message));
 assert(stage(256));assert(!p::seal(16,stream,message));assert(!p::seal(0,stream,message));
 assert(!stage(p::kBank-96));assert(!stage(1));
 // Malformed/truncated messages never authorize attribution.
 message=owned;message.claims[1].offset=256;assert(!p::valid_message(message));
 message=owned;message.stream[256+111]^=1;assert(!p::valid_message(message));
 message=owned;message.qwc=6;assert(!p::valid_message(message));
 // Capacity and changed-stream fallback cannot disturb original bytes.
 p::configure(true);for(unsigned i=0;i<p::kClaims;++i)assert(stage(i*112));assert(!stage(p::kClaims*112));
 p::configure(true);stream=owned.stream;auto original=stream;assert(stage(256));p::observe_dma(0x80000000,stream,false);
 assert(stream==original&&p::receipt_count==1&&p::receipts[0].identity.component_index==7);
 assert(stage(256));p::observe_dma(0x80000000,stream,true);assert(!p::seal(0,stream,message));
 assert(stage(256));p::observe_dma(0x100000,stream,false);assert(!p::seal(0,stream,message));
 p::configure(true);for(unsigned i=0;i<p::kReceipts+1;++i){assert(stage(256));p::observe_dma(0x80000000,stream,false);}
 assert(p::receipt_count==p::kReceipts&&p::stats.overflow);
 // Exhaustion cannot wrap, including configure/reset. No shared caption token.
 p::configure(true);p::next_serial=std::numeric_limits<std::uint64_t>::max();assert(stage(256));assert(p::seal(0,stream,message));
 assert(message.serial==std::numeric_limits<std::uint64_t>::max());p::configure(true);assert(!stage(256));
 std::cout<<"PASS 112-byte revision/ABA, immutable mixed stream, terminal mismatch, bank isolation, capacity, state epoch and serial exhaustion; DMA only, NOT GIF/GPU identity\n";
}
