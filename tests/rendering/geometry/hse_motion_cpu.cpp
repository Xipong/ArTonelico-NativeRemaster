// Synthetic HSE commands and a mirrored billboard. No game data required.
#include "at1_scene_capture.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include <iostream>

int main() try {
    using namespace ps2;
    namespace scene=at1_scene_capture::battle_body;
    using ee_fixture::check;
    constexpr unsigned clip=0x110000,commands=clip+32,counts=clip+64,parts=clip+68,
                       first=clip+80,second=first+28*5,sprite=clip+400;
    st8(clip,2);st32(clip+4,commands);st8(clip+8,2);st32(clip+12,counts);st32(clip+16,parts);
    for(unsigned i=0;i<2;++i) {
        st16(commands+10*i,i);st16(commands+10*i+2,20);
        const auto address=i ? second : first;
        st8(counts+i,5);st32(parts+4*i,address);
        for(unsigned j=0;j<5;++j) {
            const auto part=address+28*j;
            st16(part,i*32);st16(part+4,110+10*j-24*i);st16(part+6,91+5*j+16*i);
            st16(part+12,32);st16(part+14,40);
            st32(part+20,0x8000u);
            st16(part+24,4096);st16(part+26,4096);
        }
    }
    st32(sprite+8,clip);st32(sprite+48,fp::kOne);
    st32(sprite+140,fp::kOne);st32(sprite+144,fp::kOne);
    st16(sprite+128,4);st32(sprite+148,2);
    const auto &timeline=at1_hse_timeline::resolve(clip,0);
    const auto a=timeline.group(timeline[0]),b=timeline.group(timeline[1]);
    check(a && b,"lost timeline groups");
    // A redrawn strike changes all charts at once and adds a translucent
    // slash. The latter must not drag the registration of the body.
    auto windup=*a,hit=*b;
    auto arc=hit.front();arc.flags|=0x128u;arc.x=-130;
    hit.push_back(arc);
    const auto delta=scene::stack_shift(windup,hit,timeline[0],timeline[1],2);
    check(delta[0]==24 && delta[1]==16,"mirrored strike drifted with the effect");
    using Motion=scene_source::BattleShift;
    Motion left{},right{};
    left.duration=5*visual_state::tick_ns;right.duration=2*visual_state::tick_ns;
    left.outgoing={15,10};right.incoming={-9,-6};
    check(left.offset(0,visual_state::tick_ns)==Motion::Shift{} &&
        right.offset(right.duration,visual_state::tick_ns)==Motion::Shift{},"redraw changed the endpoints");
    const auto lead=left.offset(left.duration,visual_state::tick_ns);
    const auto tail=right.offset(0,visual_state::tick_ns);
    check(lead[0]-tail[0]==delta[0] && lead[1]-tail[1]==delta[1],"redraw lost its common pivot");
    check(scene::stack_shift(windup,windup,timeline[0],timeline[1],0)==Motion::Shift{},"stable pose drifted");
    auto single=*a;single.resize(1);
    check(scene::stack_shift(single,hit,timeline[0],timeline[1],0)==Motion::Shift{},"single sprite drifted");
    const auto tick=visual_state::tick_ns;
    scene::PoseMotion pose;
    pose.update(sprite,0,a->front(),12*tick);
    const auto start=pose.shift;
    check(start && start->start==8*tick && start->duration==20*tick,"lost the command clock");
    for(int half=0;half<=34;++half)
        check(start->offset(half*tick/2,tick)==Motion::Shift{},"slow pose began moving during a hold");
    pose.update(sprite,4,a->back(),12*tick+1);
    check(pose.shift==start,"a layer acquired a separate clock");
    check(ld16(sprite+128)==4 && !ld16(sprite+126),"changed source playback");
    st16(sprite+126,1);st16(sprite+128,0);
    pose.update(sprite,0,b->front(),28*tick);
    check(pose.shift && pose.shift->incoming==tail && start->outgoing==lead,"redraw broke registration");
    check(pose.shift->offset(2*tick,tick)==Motion::Shift{},"motion leaked into the next hold");
    for(unsigned flag:{at1_hse_timeline::paused,at1_hse_timeline::reverse,at1_hse_timeline::finished}) {
        st32(sprite+148,flag);
        pose.update(sprite,0,b->front(),29*tick);
        check(!pose.shift,"an inactive sprite retained its shift");
    }
    st32(sprite+148,2);st16(sprite+132,1);
    pose.update(sprite,0,b->front(),29*tick);
    check(!pose.shift,"an explicitly selected pose shifted");
    std::cout<<"PASS HSE field and battle motion\n";
    return 0;
} catch(const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
