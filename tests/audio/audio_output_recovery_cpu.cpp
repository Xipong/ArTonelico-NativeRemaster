#include "audio_output_device.hpp"
#include "stretch.hpp"
#include <cassert>
#include <iostream>
#include <vector>
struct Ops {
    unsigned opens=0,closes=0,flushes=0,resumes=0;
    bool available=false,running=false;std::uint32_t active=0;
    std::uint32_t open(){assert(!running&&!active);++opens;return available?(active=42):0;}
    void close(std::uint32_t id){assert(id==active);running=false;active=0;++closes;}
    void flush(){assert(!running);++flushes;}
    void resume(std::uint32_t id){assert(id==active&&!running);running=true;++resumes;}
};
int main(){
    ps2sound::OutputDeviceRecovery d;Ops ops;
    assert(!d.start(0,ops)&&!d.id()&&ops.opens==1);
    for(unsigned t=1;t<2000;++t)assert(!d.poll(t,ops));assert(ops.opens==1);
    d.added(true,100);assert(!d.poll(100,ops)); // microphones are irrelevant
    d.added(false,100);assert(!d.poll(249,ops));
    ops.available=true;assert(d.poll(250,ops));assert(d.id()==42&&ops.resumes==1);
    d.removed(0,false,300,ops);d.removed(17,false,300,ops);d.removed(42,true,300,ops);assert(ops.closes==0);
    d.added(false,300);assert(!d.poll(300,ops)&&ops.opens==2); // don't steal working output
    d.removed(42,false,400,ops);assert(!d.id()&&!ops.running&&ops.closes==1);
    // A replacement may be added before the old ID's last removal arrives.
    d.added(false,401);d.added(false,440);
    assert(!d.poll(500,ops));
    d.removed(42,false,525,ops); // duplicate for the old output, not the new one
    assert(ops.opens==2&&ops.resumes==1&&ops.closes==1&&ops.flushes==2);
    assert(!d.poll(649,ops));assert(d.poll(650,ops)&&d.id()==42); // reused SDL ID is valid
    d.stop(ops);assert(!d.id()&&!ops.running&&ops.closes==2);
    d.added(false,1000);assert(!d.poll(10000,ops)); // shutdown cannot reopen
    for(bool stretch:{false,true})for(bool device_reset:{false,true}){
        ps2sound::PipeConfig config;config.stretch=stretch;ps2sound::SoundPipe pipe(config);
        std::vector<std::int16_t> input(6000*2),out(1024*2);
        for(unsigned i=0;i<6000;++i){input[i*2]=12000;input[i*2+1]=-12000;}
        pipe.push(input.data(),6000,0);pipe.render(out.data(),1024,0);
        bool heard=false;for(auto s:out)heard|=s!=0;assert(heard);
        const auto head=pipe.stats().pushed,dry=pipe.stats().dry;
        if(device_reset)pipe.device_discontinuity();else pipe.flush();
        pipe.render(out.data(),1024,10);
        for(auto sample:out)assert(sample==0); // no stale queue OR old adaptive fade sample
        assert(pipe.stats().pushed==head&&pipe.queued_ms()==0&&pipe.tempo()==1);
        assert(pipe.stats().dry==dry); // state/device changes are not underruns
        for(unsigned i=0;i<6000;++i){input[i*2]=-6000;input[i*2+1]=6000;}
        pipe.push(input.data(),6000,10.02);pipe.render(out.data(),1024,10.03);
        heard=false;for(auto s:out)heard|=s!=0;assert(heard);
        for(unsigned i=0;i<1024;++i){assert(out[i*2]<=0);assert(out[i*2+1]>=0);}
        assert(pipe.stats().pushed==head+6000);
    }
    std::cout<<"output retry/hotplug/shutdown and actual state/device audio discontinuities PASS\n";
}
