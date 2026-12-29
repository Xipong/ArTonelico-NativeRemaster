// Synthetic HSE commands and a mirrored billboard. No game data required.
#include "at1_scene_capture.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include <iostream>

int main() try {
    using namespace ps2;
    namespace scene=at1_scene_capture::actor_scene;
    using ee_fixture::check;
    constexpr unsigned clip=0x110000,commands=clip+32,counts=clip+64,parts=clip+68,
                       first=clip+80,second=first+28,sprite=clip+160;
    st8(clip,2);st32(clip+4,commands);st8(clip+8,2);st32(clip+12,counts);st32(clip+16,parts);
    for(unsigned i=0;i<2;++i) {
        st16(commands+10*i,i);st16(commands+10*i+2,8);
        const auto address=i ? second : first;
        st8(counts+i,1);st32(parts+4*i,address);
        st16(address,i*32);st16(address+4,110+4*i);st16(address+6,91-6*i);
        st16(address+12,32);st16(address+14,40);
        st32(address+20,i ? 0x42108000u : 0x8000u);
        st16(address+24,4096);st16(address+26,4096);
    }
    st32(sprite+8,clip);st32(sprite+48,fp::kOne);
    st32(sprite+140,fp::kOne);st32(sprite+144,fp::kOne);
    st16(sprite+128,4);st32(sprite+148,2);
    const auto &timeline=at1_hse_timeline::resolve(clip,0);
    const auto a=timeline.group(timeline[0]),b=timeline.group(timeline[1]);
    check(a && b,"lost timeline groups");
    auto next=*b;
    check(scene::match_part(*a,next,0)==&next[0],"metadata blocked the next drawing");
    next[0].flags^=1;
    check(!scene::match_part(*a,next,0),"accepted a flipped chart");
    next=*b;next[0].flags^=1u<<14;
    check(!scene::match_part(*a,next,0),"crossed atlas slots");
    next=*b;next.push_back(b->front());
    check(!scene::match_part(*a,next,0),"ambiguous pair matched");
    auto old_stack=*a,new_stack=*b;
    auto anchor=a->front();anchor.v=96;anchor.x=175;
    old_stack.push_back(anchor);new_stack.push_back(anchor);
    check(scene::match_part(old_stack,new_stack,0)==&new_stack[0],"anchored cloth lost its next image");
    new_stack.back().v+=48;
    check(!scene::match_part(old_stack,new_stack,0),"crossed a full redrawing of the layer stack");
    new_stack.push_back(anchor);
    check(!scene::match_part(old_stack,new_stack,0),"exchanged ink while the stack split");
    // A redrawn strike changes all charts at once and adds a translucent
    // slash. The latter must not drag the registration of the body.
    auto windup=*a,hit=*b;
    windup.resize(5,a->front());hit.resize(5,b->front());
    for(unsigned i=0;i<5;++i) {
        windup[i].x=short(i*10);hit[i].x=short(i*10-24);
        windup[i].y=short(i*5);hit[i].y=short(i*5+16);
    }
    auto arc=hit.front();arc.flags|=0x128u;arc.x=-130;
    hit.push_back(arc);
    const auto delta=scene::stack_shift(windup,hit,timeline[0],timeline[1],2);
    check(delta[0]==24 && delta[1]==16,"mirrored strike drifted with the effect");
    using Motion=scene_source::CelMotion;
    Motion left{},right{};
    left.duration=5*visual_state::tick_ns;right.duration=2*visual_state::tick_ns;
    left.outgoing={15,10};right.incoming={-9,-6};
    check(left.offset(0,visual_state::tick_ns)==Motion::Shift{} &&
        right.offset(right.duration,visual_state::tick_ns)==Motion::Shift{},"redraw changed the endpoints");
    const auto lead=left.offset(left.duration,visual_state::tick_ns);
    const auto tail=right.offset(0,visual_state::tick_ns);
    check(lead[0]-tail[0]==delta[0] && lead[1]-tail[1]==delta[1],"redraw lost its common pivot");
    check(scene::stack_shift(windup,windup,timeline[0],timeline[1],0)==Motion::Shift{},"stable pose drifted");
    scene_source::WorldDraw draw;
    draw.geometry=scene::mesh(true);
    const auto model=draw.model;
    const auto evaluate=[&](bool battle) {
        scene::describe_motion(draw,sprite,0,a->front(),battle,{1,12*visual_state::tick_ns});
        return draw.cel_motion;
    };
    const auto field=evaluate(false);
    check(field && field->step(12*visual_state::tick_ns)==12 && field->to.x==32,"bad field phase or UV");
    check(field->target[3][0]==-2 && field->target[3][1]==-23,"field chart lost mirror");
    st32(sprite+140,std::bit_cast<unsigned>(1.1f));
    st32(sprite+144,std::bit_cast<unsigned>(.75f));
    const auto body=evaluate(true);
    check(body && body->target[3][0]==-4 && body->target[3][1]==-6,"battle local transform applied twice");
    check(draw.model==model && ld16(sprite+128)==4 && !ld16(sprite+126),"changed source pose or playback");
    st32(sprite+148,at1_hse_timeline::paused);
    check(!evaluate(true),"paused battle retained motion");
    st16(sprite+126,1);st32(sprite+148,at1_hse_timeline::repeat);
    scene::describe_motion(draw,sprite,0,b->front(),true,{1,15*visual_state::tick_ns});
    check(draw.cel_motion && draw.cel_motion->to.x==0,"loop lost the first pose");
    st32(sprite+148,0);
    scene::describe_motion(draw,sprite,0,b->front(),false,{1,15*visual_state::tick_ns});
    check(draw.cel_motion && draw.cel_motion->to.x==0,"controller-driven field loop stalled");
    st8(sprite-64+225,1);
    scene::describe_motion(draw,sprite,0,b->front(),false,{1,15*visual_state::tick_ns});
    check(!draw.cel_motion,"scripted final pose must not loop");
    std::cout<<"PASS HSE field and battle motion\n";
    return 0;
} catch(const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
