#pragma once
#include "at1_model_resource.hpp"
// Diagnostic EE-thread observer only. No rendering/input/transport permission.
// Integration must bind exact source/ELF spans before configure(on=true).
namespace at1::model_resource_hooks {
struct Registers {std::uint32_t sp{},ra{},a0{},v0{},s1{},s3{};};
class Session {
public:
 bool configure(std::span<const std::uint8_t> ram,bool on=false) noexcept {clear();ram_=ram;enabled_=on&&ram.size()==(32u<<20)&&source_matches();return !on||enabled_;}
 void clear() noexcept {ledger_.clear();owner_=init_sp_=reset_sp_=0;token_={};initializing_=complete_=false;}
 void root_begin(Registers c) noexcept {
  if(!active())return;clear();if(serial_==UINT64_MAX || (c.sp&15)||c.sp<73584+304||!range(c.sp-73584,73584))return;
  owner_=c.sp-73584;epoch_={owner_,++serial_};
 }
 void root_end(Registers)noexcept {if(active())clear();}
 void init_begin(Registers c)noexcept {
  if(!active()||!owner_)return;
  if(initializing_||complete_||c.a0!=owner_||c.sp!=owner_-32||c.ra!=0x13cc04||word(c.sp+16)!=0x2dd4f8||
     word(owner_+8)!=owner_||word(owner_+12)!=0x2dbaf0||word(owner_+16)!=0x2dbb7c||word(owner_+20)!=0x2dbba0||word(owner_+24)!=0x2dbba8||
     word(owner_)!=0xffff0000u||word(owner_+28)!=0||!ledger_.bind(epoch_)){clear();return;}
  init_sp_=c.sp;initializing_=true;
 }
 void reset_begin(Registers c)noexcept {
  if(!active())return;
  // Every reset of an already tracked slot revokes it, including foreign calls.
  ledger_.retire(c.a0);
  if(token_.generation){reject();return;}
  if(!initializing_)return;
  if(c.sp!=init_sp_-224||c.ra!=0x14f468||!constructor_chain(c.sp,c.a0))return;
  auto t=ledger_.begin(c.a0);if(t){token_=*t;reset_sp_=c.sp;}
 }
 void loaded(Registers c)noexcept {
  if(!active()||!token_.generation)return;
  if(c.sp+48!=reset_sp_||c.ra!=0x14f0d4||c.s1!=token_.object||word(c.sp+32)!=0x14f474||
     !constructor_chain(reset_sp_,token_.object)||!ledger_.loaded(token_,c.v0,word(c.sp),ram_))reject();
 }
 void ready(Registers c)noexcept {
  if(!active()||!token_.generation)return;
  const auto t=token_;token_={};
  if(c.sp!=reset_sp_||c.s3!=t.object||!constructor_chain(c.sp,t.object)||!ledger_.ready(t,ram_))ledger_.retire(t.object);
  reset_sp_=0;
 }
 void init_complete(Registers c)noexcept {
  if(!active()||!initializing_)return;
  if(c.sp!=init_sp_-32||c.s1!=owner_||word(c.sp+16)!=0x13cc04||token_.generation){clear();return;}
  for(unsigned i=0;i<4;++i)if(!ledger_.lookup(owner_+70880+608*i,epoch_,ram_)){clear();return;}
  initializing_=false;complete_=true;
 }
 void retire(Registers c)noexcept {if(active()){ledger_.retire(c.a0);if(c.a0==token_.object)reject();}}
 void freed(Registers c)noexcept {if(active()){ledger_.freed(c.a0);if(token_.generation)reject();}}
 void shop_retire(Registers c)noexcept {if(active()&&c.a0==owner_)clear();}
 std::optional<model_resource::Extent> constructing()const noexcept {if(!enabled_||!initializing_||!token_.generation||!source_matches())return {};return ledger_.constructing(token_,epoch_);}
 std::optional<model_resource::Extent> lookup(std::uint32_t object)const noexcept {if(!enabled_||!complete_||!source_matches())return {};return ledger_.lookup(object,epoch_,ram_);}
private:

 bool source_matches()const noexcept {
  struct Bound {std::uint32_t base,size;std::string_view digest;};
  constexpr Bound spans[]={
   {0x13cb48,208,"92668cff78ad4df0aa5750de9fa7e48c536fb781235fc13a2b99a42b456262a8"},
   {0x31d610,500,"053ab0790952ac6085b035b5dd8ed4189789b5077b8c671222a851ee1cf26bdd"},
   {0x3202dc,144,"6558eac6889b782fdf4189df960482cd50effcfe55e296caae6dd3b9a396e74d"},
   {0x14efe4,360,"0e0ee032b712d18b8db0a87105a4d9169c9e3b4bb533fae3afc0b1a05bc10523"},
   {0x14f43c,128,"ee1c0af181ceef84cdefdb4bce685252b56ef094e85d58fde619ab9436bc338a"},
   {0x14fda8,116,"078ac9338a2f9ffa2cf8af5eaa2a9633d6d5a9eeaa7f2db57dec3e41e7d46115"},
   {0x2dbaf0,176,"4a2e019b5be614db7e47839d0f013d29401bec48c30eed3cd808acebed9541e4"},
   {0x2dd488,596,"22cefdf032a2543d1f6b04336b2e9654fdb6db7067eeedc739c00fea76b51e8a"},
   {0x1003c0,56,"56c0c6318f1bc5c32b28604359efc6220863656e918aa43cc3bf4d6cad5aabd7"},
  };
  for(const auto&b:spans){if(!range(b.base,b.size))return false;const auto h=model_resource::detail::sha256(ram_.subspan(b.base,b.size));
   for(unsigned i=0;i<32;++i){auto nib=[](char c){return unsigned(c<='9'?c-'0':c-'a'+10);};if(h[i]!=nib(b.digest[2*i])*16+nib(b.digest[2*i+1]))return false;}}
  return true;
 }
 bool active()noexcept {if(!enabled_)return false;if(!source_matches()){enabled_=false;clear();return false;}return true;}
 bool range(std::uint32_t a,std::uint32_t n)const noexcept {return a>=16&&a<=ram_.size()&&n<=ram_.size()-a;}
 std::uint32_t word(std::uint32_t a)const noexcept {std::uint32_t v{};if(range(a,4))std::memcpy(&v,ram_.data()+a,4);return v;}
 bool constructor_chain(std::uint32_t s,std::uint32_t object)const noexcept {
  if(!owner_||!range(s,256)||s!=init_sp_-224)return false;
  const auto b=owner_+70880,p=owner_+70768,index=word(s);
  return index<4&&object==b+608*index&&word(s+8)==b&&word(s+16)==12&&word(s+24)==0x8bc048&&word(s+32)==0x320334&&
   word(s+48)==p&&word(s+56)==b&&word(s+88)==0x31d704&&word(s+96)==p&&word(s+104)==owner_&&
   word(s+160)==0x31d634&&word(s+176)==0x2dbb1c&&word(s+208)==0x13cc04&&word(s+240)==0x2dd4f8;
 }
 void reject()noexcept {ledger_.retire(token_.object);token_={};reset_sp_=0;}
 std::span<const std::uint8_t> ram_;model_resource::Ledger ledger_;model_resource::Epoch epoch_{};model_resource::Token token_{};
 std::uint64_t serial_{};std::uint32_t owner_{},init_sp_{},reset_sp_{};bool enabled_{},initializing_{},complete_{};
};
}

#include "ps2/cpu.hpp"
namespace ps2::at1_model_resource_hooks {
inline at1::model_resource_hooks::Session session;
inline at1::model_resource_hooks::Registers registers(const Cpu&c)noexcept {
 return {c.r[29].w[0],c.r[31].w[0],c.r[4].w[0],c.r[2].w[0],c.r[17].w[0],c.r[19].w[0]};
}
#define AT1_MODEL_OBSERVER(name) inline void name(const Cpu&c)noexcept {session.name(registers(c));}
AT1_MODEL_OBSERVER(root_begin)
AT1_MODEL_OBSERVER(root_end)
AT1_MODEL_OBSERVER(init_begin)
AT1_MODEL_OBSERVER(init_complete)
AT1_MODEL_OBSERVER(reset_begin)
AT1_MODEL_OBSERVER(loaded)
AT1_MODEL_OBSERVER(ready)
AT1_MODEL_OBSERVER(retire)
AT1_MODEL_OBSERVER(freed)
AT1_MODEL_OBSERVER(shop_retire)
#undef AT1_MODEL_OBSERVER
}

