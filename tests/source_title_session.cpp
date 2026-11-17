#include "at1_source_title_session.hpp"
#include <cassert>
#include <array>
#include <iostream>
#include <limits>
struct Legacy {std::uint32_t object{},entry{};bool ready{},pending{};};
static unsigned checks;
static void walk(at1::source_ui::SourceModalSession now,Legacy old,unsigned depth){
    assert(now.object()==old.object&&now.entry()==old.entry&&now.ready()==old.ready&&now.child_pending()==old.pending);++checks;
    if(!depth)return;
    for(unsigned event=0;event<9;++event){
        auto n=now;auto o=old;
        switch(event){
        case 0:n.reset();o.object=o.entry=0;o.ready=o.pending=false;break;
        case 1:n.begin(0x200000,0x2009a0);o.object=0x200000;o.entry=0x2009a0;break;
        case 2:n.begin(0,0);o.object=o.entry=0;break;
        case 3:n.begin(UINT32_MAX,UINT32_MAX);o.object=o.entry=UINT32_MAX;break;
        case 4:n.mark_ready(false);o.ready=false;break;
        case 5:n.mark_ready(true);o.ready=true;break;
        case 6:n.suspend_child();o.pending=true;break;
        case 7:n.resume_child();o.pending=false;break;
        case 8:n.end();o.ready=false;o.pending=true;o.object=o.entry=0;break;
        }
        walk(n,o,depth-1);
    }
}
int main(){walk({}, {},6);assert(checks==597871);
    std::array<at1::source_ui::SourceModalSession,3> sessions;
    for(unsigned i=0;i<3;++i){sessions[i].begin(100+i,200+i);sessions[i].mark_ready(true);sessions[i].suspend_child();}
    auto closed=sessions;closed[1].reset();assert(!closed[1].object()&&!closed[1].entry()&&!closed[1].ready()&&!closed[1].child_pending());
    for(unsigned i:{0u,2u})assert(closed[i].object()==sessions[i].object()&&closed[i].entry()==sessions[i].entry()&&closed[i].ready()&&closed[i].child_pending());
    auto ended=sessions;ended[0].end();assert(!ended[0].object()&&!ended[0].ready()&&ended[0].child_pending());
    assert(ended[1].object()==101&&ended[2].object()==102);
std::cout<<"title session equivalence PASS: "<<checks<<" state observations\n";}
