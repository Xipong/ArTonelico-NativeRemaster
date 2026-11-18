#include "at1_interaction_environment.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <vector>
using at1::input::InteractionEnvironment;
struct Request{bool focus,wide;std::uint64_t revision;};
struct Expected{bool available{},wide{};std::uint64_t revision{};};
static_assert(InteractionEnvironment{}==InteractionEnvironment::capture(false,false,0));
int main(){
    constexpr std::array<std::uint64_t,8> revisions={0,1,2,3,UINT32_MAX,std::uint64_t(UINT32_MAX)+1,UINT64_MAX-1,UINT64_MAX};
    std::vector<Request> inputs;
    for(bool focus:{false,true})for(bool wide:{false,true})for(auto revision:revisions)inputs.push_back({focus,wide,revision});
    unsigned checks=0;
    for(const auto&a:inputs)for(const auto&b:inputs)for(const auto&c:inputs){
        InteractionEnvironment state;Expected old;
        for(const auto&r:{a,b,c}){
            const bool available=r.focus&&r.revision;
            const bool changed=old.available!=available||old.revision!=r.revision||old.wide!=r.wide;
            const auto next=InteractionEnvironment::capture(r.focus,r.wide,r.revision);
            assert((state!=next)==changed);
            old={available,r.wide,r.revision};state=next;
            assert(state.available()==old.available&&state.wide_layout()==old.wide&&state.revision()==old.revision);++checks;
        }
    }
    assert(checks==98304);
    // Focus changes cannot invalidate an already unavailable zero-revision
    // context; a valid viewport and focus are both required for interaction.
    assert(InteractionEnvironment::capture(true,false,0)==InteractionEnvironment::capture(false,false,0));
    assert(!InteractionEnvironment::capture(false,true,7).available());
    assert(InteractionEnvironment::capture(true,true,7).available());
    std::cout<<"interaction environment parity PASS: "<<checks<<" transitions\n";
}
