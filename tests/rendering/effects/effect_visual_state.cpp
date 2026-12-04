#include "at1/effect_visual_state.hpp"
#include <cassert>
#include <cmath>
#include <cstdint>

using namespace at1::vulkan_scene;
static void close(float a,float b,float tolerance=0.0002f) { assert(std::abs(a-b)<tolerance); }
static SpriteState sprite(float x=0) {
    SpriteState s{};
    s.x={x,1,0,0};s.y={0,0,1,0};s.chart={640,448,1,0};s.params={1,1,0,1};
    s.tint={1,1,1,1};
    for (unsigned i=0;i<4;++i)s.model[i][i]=s.view[i][i]=s.projection[i][i]=1;
    return s;
}
int main() {
    // The same analytic movement is sampled on output grids that do not
    // divide the 60 Hz publication clock. Output calls never advance it.
    for (const int hz:{70,117,144,170,237}) {
        EffectVisualState owner;
        owner.publish(sprite(),9,12,0);
        std::int64_t published=0;
        for (std::int64_t image=0;image<2*hz;++image) {
            const auto time=image*1'000'000'000ll/hz;
            while (published*1'000'000'000ll/60<time) {
                ++published;
                const auto tick=published*1'000'000'000ll/60;
                owner.publish(sprite(float(double(tick)*30/1e9)),9,12,tick);
            }
            const auto a=owner.evaluate(time),b=owner.evaluate(time);
            close(a.x[0],float(double(time)*30/1e9));
            assert(a==b);
        }
    }
    EffectVisualState owner;
    owner.publish(sprite(0),1,5,0);
    owner.publish(sprite(10),1,5,20'000'000);
    close(owner.evaluate(5'000'000).x[0],2.5f);
    close(owner.evaluate(10'000'000).x[0],5.f);
    // Pausing an owner does not extrapolate motion; resource/epoch cuts do
    // not borrow an earlier actor's transform.
    owner.publish(sprite(10),1,5,40'000'000);
    close(owner.evaluate(35'000'000).x[0],10.f);
    close(owner.evaluate(400'000'000).x[0],10.f);
    owner.publish(sprite(99),2,5,0);
    close(owner.evaluate(1).x[0],99.f);
    owner.publish(sprite(-20),2,6,20'000'000);
    close(owner.evaluate(10'000'000).x[0],99.f);
    close(owner.evaluate(20'000'000).x[0],-20.f);

    // Future-paced publications retain both prior numeric segments. A chart
    // or lifetime event holds its old appearance until its exact source time.
    for(unsigned tick=0;tick<6;++tick)owner.publish(sprite(float(tick)),5,9,tick*16'666'667ll);
    close(owner.evaluate(55'000'000).x[0],3.3f);
    auto chart=sprite(20);chart.chart[0]=1280;
    owner.publish(chart,5,9,100'000'000);
    close(owner.evaluate(90'000'000).x[0],5.f);
    close(owner.evaluate(100'000'000).x[0],20.f);
    chart.x[0]=30;owner.publish(chart,5,9,100'000'000);
    close(owner.evaluate(90'000'000).x[0],5.f);
    close(owner.evaluate(100'000'000).x[0],30.f);

    // A part can leave an authored roster and later reuse the same offset.
    // Its next birth never moves the retired part before that boundary.
    owner.retire(110'000'000);
    owner.publish(sprite(50),5,9,120'000'000);
    close(owner.evaluate(105'000'000).x[0],30.f);
    close(owner.evaluate(115'000'000).x[0],30.f);
    close(owner.evaluate(120'000'000).x[0],50.f);

    auto stationary=sprite();stationary.params[3]=0;stationary.axis={16,0,16,16};
    owner.publish(stationary,6,9,0);owner.publish(stationary,6,9,20'000'000);
    assert(owner.evaluate(10'000'000)==stationary);

    // A rotating rigid part keeps unit axes, including non-midpoint samples.
    auto a=sprite(),b=sprite();b.x={0,0,-1,0};b.y={0,1,0,0};
    owner.publish(a,3,7,0);owner.publish(b,3,7,10'000'000);
    const auto turn=owner.evaluate(2'500'000);
    close(turn.x[1]*turn.x[1]+turn.y[1]*turn.y[1],1);
    close(turn.x[2]*turn.x[2]+turn.y[2]*turn.y[2],1);
    close(turn.x[1]*turn.x[2]+turn.y[1]*turn.y[2],0);

    // Wrapped wave phase follows its short arc. Integer cels/UVs remain an
    // authored discrete choice, independently from continuous wave motion.
    a=sprite();b=sprite();a.params[3]=b.params[3]=6;
    a.wave={6.0f,0.2f,4,8};b.wave={0.2f,0.2f,4,8};
    owner.publish(a,4,8,0);owner.publish(b,4,8,10'000'000);
    const auto wave=owner.evaluate(5'000'000);
    close(wave.wave[0],float(6.0+std::remainder(0.2-6.0,6.283184051513672)*0.5));
}
