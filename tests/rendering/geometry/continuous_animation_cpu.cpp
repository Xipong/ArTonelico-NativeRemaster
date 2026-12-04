#include "at1_hip_game_pose.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ps2::hip_pose;
unsigned checks{};
void near(float actual,double expected,const char *label) {
    ++checks;
    if(std::abs(actual-expected)>2e-5*std::max(1.,std::abs(expected)))
        throw std::runtime_error(label);
}
LocalJoint initial() {return {{13,17,19,1},{0,0,0,0},{1,1,1,0}};}
Track translation(Interpolation mode) {
    Track out;
    out.interpolation=mode;out.group={true,false,false};out.ordered=true;
    out.times={0,4};out.keys={{0,0,0,1},{8,-4,12,1}};
    return out;
}
void curves() {
    auto linear=translation(Interpolation::linear);
    auto step=translation(Interpolation::step);
    auto hermite=translation(Interpolation::hermite);
    auto bezier=translation(Interpolation::bezier);
    hermite.keys={{0,8,2,4},{0,0,0,0},{0,0,0,0}};
    bezier.keys={{0,2,6,8},{0,0,0,0},{0,0,0,0}};
    for(double frame:{0.,.125,.7,1.,1.5,2.,2.875,3.9,4.}) {
        auto value=initial();linear.sample(value,frame);
        near(value.translation[0],2*frame,"fractional linear translation");
        near(value.translation[1],-frame,"fractional linear signed translation");
        near(value.euler[0],0,"unkeyed Euler channel");
        near(value.scale[0],1,"unkeyed scale channel");
        step.sample(value,frame);near(value.translation[0],0,"authored step stays discrete");
        const auto t=frame/4.,u=1.-t;
        hermite.sample(value,frame);
        near(value.translation[0],8*(-2*t*t*t+3*t*t)+2*(t*t*t-2*t*t+t)+4*(t*t*t-t*t),
             "fractional authored Hermite tangents");
        bezier.sample(value,frame);
        near(value.translation[0],6*u*u*t+18*u*t*t+8*t*t*t,"fractional authored Bezier controls");
    }
}
void arbitrary_rates() {
    AnimationClip clip;
    clip.tracks={translation(Interpolation::linear)};clip.destinations={0};
    for(double rate:{70.,73.,117.,144.,165.,170.,239.76}) {
        for(unsigned output=0;output<1000;++output) {
            const auto time=output/rate,frame=time*60.;
            std::array joints{initial()};clip.sample(frame,joints);
            near(joints[0].translation[0],2*std::fmod(frame,4.),"render frequency changed game speed");
        }
    }
    std::array joints{initial()};clip.sample(-.25,joints);
    near(joints[0].translation[0],7.5,"previous time wraps within the authored clip");
}
void source_order() {
    AnimationClip clip;
    auto first=translation(Interpolation::linear);
    first.times={0,10};first.keys={{0,0,0,1},{10,0,0,1}};
    auto second=first;second.joint=1;second.times={0,6};second.keys[1][0]=6;
    auto last=first;last.group={false,false,true};last.keys={{1,1,1,0},{11,11,11,0}};
    clip.tracks={first,second,last};clip.destinations={0,1};
    std::array joints{initial(),initial()};clip.sample(17.5,joints);
    near(joints[0].translation[0],7.5,"first track receives first cursor reduction");
    near(joints[1].translation[0],1.5,"later joint receives the authored reduced cursor");
    near(joints[0].scale[0],2.5,"later channel keeps graph ordering");
}
}
int main() {
    curves();arbitrary_rates();source_order();
    std::cout<<checks<<" authored fractional animation checks passed\n";
}
