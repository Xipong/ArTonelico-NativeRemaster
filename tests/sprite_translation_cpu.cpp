#include "sprite_translation.hpp"
#include <cassert>
#include <iostream>
#include <functional>
struct Command {unsigned pipeline,x,y,param;};
struct Submission {std::uint64_t scene_submission{};std::vector<Command>commands;std::vector<unsigned>params,arena;};
using ps2::at1_scene_provenance::GpuReceipt;
using ps2::gs::isolated_replay::translate_sprite;
int main() {
    Submission original;original.scene_submission=7;original.commands={{2,1,1,0}};
    original.params.resize(64);original.arena.resize(256,0);auto &a=original.arena;
    original.params[1]=64;original.params[2]=96;
    auto f=[](float v){return std::bit_cast<unsigned>(v);};
    a[65]=1;a[66]=2|(2<<16);a[67]=5|(5<<16);
    a[68]=f(2);a[69]=f(2);a[70]=f(4);a[71]=f(4);
    a[106]=a[107]=15<<16;
    GpuReceipt r;r.submission=7;r.queue_completed=true;r.source.serial=1;
    r.source.bound=true;r.source.count=1;r.groups_x=r.groups_y=1;
    std::copy_n(a.begin()+64,28,r.shape.begin());std::copy_n(a.begin()+96,40,r.setup.begin());
    std::copy(original.params.begin(),original.params.end(),r.params.begin());
    unsigned count=0;
    auto reject=[&](auto mutate,float dx=1,float dy=0,unsigned scale=1,unsigned tile=16){
        auto s=original;auto receipt=r;mutate(s,receipt);const auto before=s;
        assert(!translate_sprite(s,receipt,dx,dy,scale,tile,2));
        assert(s.arena==before.arena&&s.params==before.params);++count;
    };
    auto none=[](auto&,auto&){};
    reject([](auto&s,auto&){++s.scene_submission;});
    reject([](auto&,auto&r){r.queue_completed=false;});
    reject([](auto&,auto&r){r.source.serial=0;});
    reject([](auto&,auto&r){r.source.bound=false;});
    reject([](auto&,auto&r){r.source.rejected=true;});
    reject([](auto&,auto&r){r.source.command=10;});
    reject([](auto&s,auto&){s.commands[0].pipeline=3;});
    reject([](auto&s,auto&){s.commands[0].param=1;});
    reject([](auto&s,auto&){s.commands[0].x=2;});
    reject([](auto&s,auto&){s.params.pop_back();});
    reject([](auto&s,auto&){s.params[40]=1;});
    reject([](auto&s,auto&){s.arena[68]=0;});
    reject([](auto&s,auto&){s.arena[100]=1;});
    reject([](auto&,auto&r){r.source.batch=1;});
    reject([](auto&,auto&r){r.source.count=0;});
    reject([](auto&s,auto&r){s.arena[65]=r.shape[1]=0;});
    reject([](auto&s,auto&r){s.arena[70]=r.shape[6]=0;});
    reject([](auto&s,auto&r){s.arena[66]=r.shape[2]=0;});
    reject([](auto&s,auto&r){s.params[1]=r.params[1]=~0u;});
    reject([](auto&s,auto&r){s.params[2]=r.params[2]=~0u;});
    reject([](auto&s,auto&r){s.arena[64]=r.shape[0]=~0u;});
    reject(none,std::numeric_limits<float>::infinity());
    reject(none,0,std::numeric_limits<float>::quiet_NaN());
    reject(none,1e30f);reject(none,15);reject(none,0,0,0);reject(none,0,0,7);reject(none,0,0,1,7);
    ps2::at1_scene_provenance::minimum_serial.store(2);reject(none);
    ps2::at1_scene_provenance::minimum_serial.store(1);
    for(float delta : {0.f,0.25f,1.f,2.f,4.f}){
        auto s=original;assert(translate_sprite(s,r,delta,delta,1,16,2));
        assert(s.params==original.params&&original.arena==a);
        for(unsigned i=0;i<a.size();++i)if(i<66||i>69)assert(s.arena[i]==a[i]);
        assert(std::bit_cast<float>(s.arena[68])==2+delta);++count;
        if(delta!=0){const auto before=s.arena;assert(!translate_sprite(s,r,delta,0,1,16,2));assert(s.arena==before);++count;}
    }
    std::cout<<count<<" owned translation acceptance/refusal cases PASS\n";
}
