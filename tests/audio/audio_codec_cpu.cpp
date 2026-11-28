#include "at1_audio_codec.hpp"
#include <cassert>
#include <random>
#include <iostream>
#include "audio_codec_reference.inc"
int main(){
 using namespace at1::audio::adx;
 std::mt19937 random(42);
 unsigned checks=0;
 for(unsigned i=0;i<8192;++i){
  std::array<std::uint8_t,16> bytes;for(auto&v:bytes)v=random();
  const std::uint16_t scale=std::uint16_t(1+random()%8192);
  Coefficients c{std::int16_t(random()),std::int16_t(random())};
  History h{std::int16_t(random()),std::int16_t(random())};
  if(i==0){c={-32768,-32768};h={-32768,-32768};bytes.fill(0x88);}
  const auto old=reference::decode_adx_block(bytes.data(),scale,{c.newest,c.older},{h.newest,h.older});
  const auto now=decode_block(bytes,scale,c,h);
  assert(now.pcm==old.pcm && now.history.newest==old.history.newest && now.history.older==old.history.older);
  assert(now.final_pair.first==old.final_pair.first && now.final_pair.second==old.final_pair.second);
  assert(now.final_pair.raw_first==old.final_pair.raw_first && now.final_pair.raw_second==old.final_pair.raw_second);
  assert(now.final_pair.old_newest==old.final_pair.old_newest && now.final_pair.low_nibble==old.final_pair.low_delta);
  assert(24+16*43+3*int(now.clipped_samples)==old.cycles);
  const std::array<std::uint8_t,2> header{std::uint8_t(random()),std::uint8_t(random())};
  const std::uint16_t seed=random();const std::int16_t multiplier=random(),increment=random();
  const auto a=Header::read(header,seed,multiplier,increment);
  const auto b=reference::AdxBlockHeader::read(header.data(),seed,multiplier,increment);
  assert(a.scale==b.scale && a.next_seed==b.next_seed && a.end==b.end);
  ++checks;
 }
 // Independently authored, predictor-free vector: signed nibbles retain order.
 std::array<std::uint8_t,16> ramp;for(unsigned i=0;i<16;++i)ramp[i]=std::uint8_t((i<<4)|(15-i));
 const auto r=decode_block(ramp,100,{},{});
 for(unsigned i=0;i<32;++i){unsigned nibble=i%2?15-i/2:i/2;assert(r.pcm[i]==(int(nibble)-16*int(nibble>=8))*100);}
 std::cout<<"codec vectors "<<checks<<" plus signed-nibble golden vector\n";
}
