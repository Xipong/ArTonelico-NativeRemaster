#include "at1_native_packets.hpp"
#include <iostream>
#include <stdexcept>
using namespace at1::native_packets;
unsigned checks=0;
void check(bool value) {
    ++checks;
    if(!value)throw std::runtime_error("multi claim check "+std::to_string(checks));
}
std::array<std::uint8_t,8192> bytes{};
auto packet(unsigned offset){return std::span<const std::uint8_t,80>(bytes.data()+offset,80);}
at1::native_ui::Canvas canvas() {
    at1::native_ui::Canvas value;value.width=value.height=2;value.rgba.assign(4,0x80ffffff);
    value.textured_state=true;value.texture_tail.rgbaq=0x80808080;
    value.texture_tail.xyz0=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<16);
    value.texture_tail.xyz1=std::uint64_t(1730*16)|(std::uint64_t(1826*16)<<16);
    return value;
}
void stamp(unsigned offset) {
    const std::array<std::uint64_t,3> header{0x8400000000008001ull,0xf5353160ull,0x156};
    std::memcpy(bytes.data()+offset,header.data(),24);
}
void clean(){reset();ps2::scratch_revision::invalidate();bytes.fill(0);}
int main(){try{
    for(unsigned bank:{0u,8192u}) {
        clean();
        const unsigned count=std::min<std::size_t>(kMaxClaims,bytes.size()/80-1);
        for(unsigned i=0;i<count;++i)stamp(i*80);
        for(unsigned i=count;i-->0;)check(stage(bank+i*80,packet(i*80),canvas()));
        check(has_staged(bank) && !has_staged(bank^8192));
        check(stage(bank+80,packet(80),canvas())); // replace same source claim
        if(count==kMaxClaims) {
            stamp(count*80);
            check(!stage(bank+count*80,packet(count*80),canvas()));
        }
        Message message;check(seal(bank,bytes,message));
        check(message.claim_count==count && valid_message(message));
        check(!has_staged(bank) && std::ranges::equal(message.packet,bytes));
        std::vector<std::uint64_t> tokens;
        for(unsigned i=0;i<count;++i) {
            const auto &claim=message.claims[i];
            check(claim.offset==i*80 && claim.qwc==5 && claim.token);
            check(std::find(tokens.begin(),tokens.end(),claim.token)==tokens.end());tokens.push_back(claim.token);
            at1::native_ui::Canvas value;
            check(take(claim.token,packet(i*80),value));
            check(value.width==2 && value.height==2 && value.rgba==canvas().rgba);
            check(!take(claim.token,packet(i*80),value));
        }
        check(!seal(bank,bytes,message));
    }
    // Scratch invalidation removes only its source claim and admits a fresh one.
    clean();stamp(0);stamp(80);stamp(160);
    check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));
    ps2::scratch_revision::written(0,1);check(stage(160,packet(160),canvas()));
    Message message;check(seal(0,bytes,message));
    check(message.claim_count==2 && message.claims[0].offset==80 && message.claims[1].offset==160);
    drop_message(message);
    for(unsigned i=0;i<message.claim_count;++i) {
        at1::native_ui::Canvas value;check(!take(message.claims[i].token,packet(message.claims[i].offset),value));
    }
    // A mismatching packet revokes that claim while its neighbour survives.
    clean();stamp(0);stamp(80);check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));bytes[30]^=1;
    check(seal(0,bytes,message));check(message.claim_count==1 && message.claims[0].offset==80);drop_message(message);
    clean();stamp(0);stamp(48);check(stage(48,packet(48),canvas()));check(stage(0,packet(0),canvas()));
    check(seal(0,bytes,message));check(message.claim_count==1 && message.claims[0].offset==0);drop_message(message);
    clean();stamp(80);check(stage(80,packet(80),canvas()));
    check(!seal(0,std::span(bytes).first(80),message));check(!has_staged(0));

    // Fill through the public admission boundary, without depending on the
    // registry's slot count or token encoding. Pressure must be recoverable.
    clean();stamp(0);std::vector<std::uint64_t> busy;
    for(unsigned attempts=0;attempts<4096;++attempts) {
        check(stage(0,packet(0),canvas()));
        if(!seal(0,std::span(bytes).first(80),message))break;
        check(message.claim_count==1);busy.push_back(message.claims[0].token);
    }
    check(!busy.empty() && busy.size()<4096 && !has_staged(0));
    check(stage(0,packet(0),canvas()));check(!seal(0,bytes,message));
    const auto retired=busy.front();drop(retired);
    check(stage(0,packet(0),canvas()));check(seal(0,bytes,message));
    const auto replacement=message.claims[0].token;check(replacement!=retired);
    at1::native_ui::Canvas remaining;
    check(!take(retired,packet(0),remaining));check(take(replacement,packet(0),remaining));
    reset();
    for(const auto token:busy)check(!take(token,packet(0),remaining));

    for(unsigned bank:{0u,8192u})for(unsigned i=0;i<8;++i) {
        stamp(i*80);check(stage(bank+i*80,packet(i*80),canvas()));
    }
    discard_pending();check(!has_staged(0) && !has_staged(8192));
    check(!seal(0,bytes,message) && !seal(8192,bytes,message));
    clean();stamp(0);stamp(80);check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));
    check(seal(0,bytes,message));
    for(unsigned why=0;why<8;++why) {
        auto bad=message;
        if(why==0)bad.claim_count=bad.claims.size()+1;if(why==1)bad.claim_count=0;
        if(why==2)bad.claims[0].qwc=2;if(why==3)bad.claims[0].offset=1;
        if(why==4)bad.claims[1].offset=64;if(why==5)bad.claims[1].token=bad.claims[0].token;
        if(why==6)bad.qwc=bytes.size()/16+1;if(why==7)bad.claims[0].token=0;
        check(!valid_message(bad));
    }
    for(const auto qwc:{message.qwc,message.qwc+1}) {
        auto bad=message;bad.claims[1].qwc=qwc;check(!valid_message(bad));
    }
    const auto first_token=message.claims[0].token,second_token=message.claims[1].token;
    auto malformed=message;malformed.claim_count=0xffffffff;drop_message(malformed);
    check(!take(first_token,packet(0),remaining) && !take(second_token,packet(80),remaining));
    // Inject the otherwise unreachable numeric boundary, then observe only
    // public token delivery/refusal; no token may wrap into an earlier claim.
    clean();stamp(0);stamp(80);next_token=std::numeric_limits<std::uint64_t>::max();
    check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));check(seal(0,bytes,message));
    check(message.claim_count==1 && message.claims[0].token==std::numeric_limits<std::uint64_t>::max());
    reset();check(stage(0,packet(0),canvas()));check(!seal(0,bytes,message));check(!has_staged(0));
    std::cout<<"PASS "<<checks<<" multi-claim delivery checks\n";
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
