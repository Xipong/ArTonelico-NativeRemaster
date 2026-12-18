#include "at1_dialogue_anchor_intent.hpp"
#include <cassert>
#include <cstdio>
using namespace at1::dialogue_scene::actor_anchor;
int main(){
    namespace scene=at1::dialogue_scene;
    struct Example {at1::camera::AspectRatio ratio; int center,edge;};
    for (const Example test : {Example{{4,3},0,0},Example{{16,9},107,106},
                               Example{{16,10},64,64},Example{{21,9},240,240}}) {
        const auto scale=at1::camera::x_scale(test.ratio);
        for (int sign : {-1,1}) {
            const scene::PortraitLink portrait{1,2,3,sign<0 ? 1u : 2u};
            const scene::Placement centered{{200,80,440,180},200,200};
            assert(scene::portrait_offset(centered,scale,portrait)==sign*test.center);
            const int x=sign<0 ? 8 : 392;
            const scene::Placement edge{{x,80,x+240,180},x,x};
            const int dx=scene::portrait_offset(edge,scale,portrait);
            assert(dx==sign*test.edge);
            assert(edge.shift(scale)==0);
            auto ink=edge;
            ink.original_x+=dx;
            assert(ink.shift(scale)==dx);
        }
    }
    const Invocation id{7,42,3,9,0xc3fb98,0x180040,0x150000};
    const StockAnchor stock{6,1,0,-116,-16,200,16};
    const Canonical geometry{{8,80,240,180},{19,137,58,180},-16,8,11,-16,0,0};
    const RecordOwner owner{0x180000,0x150000,actor_tip_record,actor_tip_resource,0x11907c,0x1401ec,0,0,0};
    const TipBounds tip{(19+1728)*16,(137+1824)*16,(58+1728)*16,(180+1824)*16};
    SourceInvocation source;
    const auto prepare=[&]{source.begin(id);assert(source.observe_stock(id,stock));
        const auto plan=source.prepare(id,geometry,.75f);assert(plan && plan->body_dx==-98 && plan->tip_dx==-31);};
    prepare();const auto completed=source.complete(id,owner,tip);
    assert(completed && completed->body_dx==-98 && completed->tip_dx==-31);
    assert(!source.complete(id,owner,tip));
    for(unsigned mode=0;mode<7;++mode){
        prepare();auto changed=owner;auto bounds=tip;
        if(mode==0)changed.resource+=20;
        if(mode==1)changed.list_stack+=16;
        if(mode==2)changed.context+=16;
        if(mode==3)changed.wrapper_return+=4;
        if(mode==4)changed.draw_return+=4;
        if(mode==5)changed.image=1;
        if(mode==6)bounds.x0+=1;
        assert(!source.complete(id,changed,bounds));
        assert(!source.complete(id,owner,tip));
    }
    prepare();auto other=owner;other.record-=48;
    assert(!source.complete(id,other,tip));assert(source.complete(id,owner,tip));
    prepare();auto stale=id;++stale.serial;
    assert(!source.complete(stale,owner,tip));assert(source.complete(id,owner,tip));
    prepare();source.revoke();assert(!source.complete(id,owner,tip));
    std::puts("NATIVE_ACTOR_TIP_SOURCE PASS source_owner=exact native_tip=single_use scratch_dependency=0");
}
