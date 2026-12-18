#include "at1_field_pointer.hpp"
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace ps2::at1_field_pointer;
constexpr unsigned camera=0x1400000, grid_cells=0x1500000, records=0x1510000, sp=0x1b00000;
constexpr Matrix persp{512,0,0,0, 0,512,0,0,
    2048,1948,1,1, 204800,219800,100,100};
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Fixture {
    std::vector<std::uint8_t> ram=std::vector<std::uint8_t>(32*1024*1024);
    Walk walk;
    desktop_input::VisualCamera displayed;
    Fixture(){
        at1::field_grid::collision_owner().reset();
        put(grid,1|(10u<<16)|(10u<<24));put(grid+12,grid_cells);
        ram[grid_cells]=1;put(grid_cells+4,records);
        ram[0xadea6a]=ram[0xadea6b]=128;
        put(camera_slot,camera);
        for(unsigned i=0;i<16;++i)put(camera+960+4*i,as_int(persp[i]));
        at(actor+96,{26,0,24});put(actor+416,0xaabbcd81u);
    }
    void floor(unsigned x,unsigned z) {
        const auto cell=grid_cells+8*(z*10+x);
        ram[cell]=1;
        put(cell+4,records);
    }
    unsigned follow(unsigned frame) {
        for(unsigned n=0;n<128;++n) {
            if(n) ready(frame+n);
            auto motion=move();
            if(!walk.drive(motion,ram,frame+n))return n;
            const auto next=position(ram,sp-112);
            check(distance(next,position(ram,actor+96))<=12.001,"step exceeded the run limit");
            const auto cell=unsigned(next[0]/at1::field_grid::kCellSize)+10*unsigned(next[2]/at1::field_grid::kCellSize);
            check(ram.at(grid_cells+cell*8),"route crossed a missing floor");
            at(actor+96,next);
            motion.r[31].w[0]=sweep_pc;
            walk.after_sweep(motion,ram,frame+n);
        }
        throw std::runtime_error("route did not settle");
    }
    static std::uint32_t as_int(float f){return std::bit_cast<std::uint32_t>(f);}
    void put(unsigned a,unsigned value){for(unsigned i=0;i<4;++i)ram.at(a+i)=value>>(8*i);}
    void at(unsigned a,Position p){for(unsigned i=0;i<3;++i)put(a+4*i,as_int(p[i]));}
    ps2::Cpu tick(){
        ps2::Cpu c{};c.r[29].w[0]=sp;c.r[31].w[0]=0x199130;
        c.r[4].w[0]=actor;c.r[5].w[0]=grid;put(sp+8,0x198f60);
        return c;
    }
    void ready(std::uint64_t f){
        const auto c=tick();check(begin_owner(c,ram),"source owner");
        check(walk.tick(area(ram),f,sp),"current tick");
    }
    ps2::Cpu move(std::uint32_t ra=drive_pc){
        ps2::Cpu c{};c.r[29].w[0]=sp-112;c.r[31].w[0]=ra;
        c.r[17].w[0]=actor;c.r[19].w[0]=grid;
        put(sp-8,0x199130);at(sp-112,position(ram,actor+96));
        return c;
    }
    bool capture(std::uint64_t f,bool wide=false,bool complete=true){
        ps2::Cpu c{};c.r[29].w[0]=sp-48;c.r[14].w[0]=camera;c.r[15].w[0]=camera+208;
        put(sp-16,draw_done_pc);
        displayed={};displayed.identity=(std::uint64_t(camera)<<32)|0x1234;
        displayed.generation=1;displayed.source_sample=f;
        displayed.x_scale=wide?at1::camera::active_x_scale():1.f;
        for(unsigned i=0;i<16;++i)displayed.matrix[i]=std::bit_cast<float>(View(ram).u32(camera+960+4*i));
        walk.capture(c,ram,f,5,wide,nullptr,displayed);
        c.r[29].w[0]=sp;c.r[31].w[0]=draw_done_pc;
        if(complete)walk.draw_done(c,ram,f);
        auto image=walk.collected(ram,f);
        if(!image.frame)return false;
        walk.remember(image); // the Coordinator only calls this after matching present ACK
        return true;
    }
    bool click(std::uint64_t frame,bool wide=false,std::uint64_t viewport=5,double x=28,double z=42,
               double scale=.75,double camera_x=0){
        const double sx=320+512*(x-camera_x)/(z+100),sy=124+25000/(z+100);
        const double shown=wide?320+(sx-320)*scale:sx;
        return walk.click(ram,frame,viewport,wide,int(shown*65536/640),int(sy*65536/448),displayed);
    }
};
}
int main(){
    {
        Fixture iso;
        const Matrix camera_matrix{905,226,876,0, 0,1239,-320,0, 905,-226,-876,0,
                                   2048*1024,2048*1024,0,1024};
        for(unsigned i=0;i<16;++i)iso.put(camera+960+4*i,Fixture::as_int(camera_matrix[i]));
        iso.ready(1);
        check(iso.capture(1),"orthographic field camera was not collected");
    }
    Fixture f;
    auto c=f.tick();f.put(sp+8,0x1a1244);check(!begin_owner(c,f.ram),"foreign gameplay loop");
    f.ready(30);
    check(!f.click(30),"unacknowledged camera");
    check(!f.capture(30,false,false),"partial draw");
    check(f.capture(30),"complete camera");
    check(!f.click(30,false,6),"retired viewport revision");
    check(!f.click(29),"unpresented image");
    check(!f.click(30,true),"affine mismatch");
    f.put(0xadea28,0xffff0000u);
    check(f.click(30),"valid clicked ground");
    c=f.move();
    check(!manual(c,f.ram),"retail released pad must not clear the click queue");
    const Ram observed(f.ram.data(),f.ram.size(),+[](std::uint32_t at,std::size_t bytes){
        constexpr unsigned pending_backdrop=0x1870000;
        check(at>pending_backdrop || bytes<=pending_backdrop-at,"field movement observed unrelated pixels");
    });
    unsigned writes=0;
    check(f.walk.drive(c,observed,30,[&](unsigned at,std::uint8_t byte){
        const auto candidate=c.r[29].w[0];
        check(at==actor+416 || (at-candidate)<4 || (at-(candidate+8))<4,
              "field movement wrote outside the candidate and facing byte");
        ++writes;f.ram.at(at)=byte;
    })&&c.r[2].d[0]==1&&writes==9,"candidate movement with retail released pad");
    auto cur=position(f.ram,actor+96),candidate=position(f.ram,sp-112);
    check(cur==Position{26,0,24},"no direct teleport/actor pos write");
    check(std::abs(distance(cur,candidate)-12.)<.001,"normalized click run step");
    check(candidate[1]==cur[1]&&View(f.ram).u32(actor+416)==0xaabbcd25u,"original Y and facing flag");
    check(f.ram[0xadea6a]==128&&f.ram[0xadea6b]==128&&View(f.ram).u32(0xadea28)==0xffff0000u&&
          !View(f.ram).u32(0xadea30),"no controller state mutation");
    check(!f.walk.drive(c,f.ram,30),"duplicate update");
    // Substitute a blocked sweep's output for this portable test. No actual
    // collision result is written by the click path. Lost progress cancels.
    c.r[31].w[0]=sweep_pc;f.walk.after_sweep(c,f.ram,30);
    check(!f.walk.destination(),"blocked sweep kept a marker");
    f.ready(31);c=f.move();check(!f.walk.drive(c,f.ram,31),"blocked step stops");
    check(f.capture(31,true)&&f.click(31,true),"wide camera inverse");
    f.ready(32);c=f.move();c.r[2].d[0]=1; // stock 1C1988 detected stick/D-pad movement
    check(!f.walk.drive(c,f.ram,32),"original manual movement wins");
    f.ready(33);c=f.move();check(!f.walk.drive(c,f.ram,33),"manual take-over retires goal");
    check(f.capture(33)&&f.click(33),"second goal");
    f.put(grid,2|(10u<<16)|(10u<<24));f.ready(34);
    c=f.move();check(!f.walk.drive(c,f.ram,34),"changed map clears goal");
    check(!f.click(33),"changed map rejects old displayed camera");
    check(f.capture(34)&&f.click(34),"fresh map camera");
    f.ready(36);c=f.move();check(!f.walk.drive(c,f.ram,36),"missed owner frame retires goal");
    check(!f.click(34),"missed frame retires pointer targets");
    {
        Fixture marker;
        marker.ready(40);
        check(marker.capture(40)&&marker.click(40),"marker floor pick");
        c=marker.move();
        check(!marker.walk.destination() && marker.walk.drive(c,marker.ram,40) && !marker.walk.destination(),
              "marker advertised a pending or unchecked step");
        const auto commit=[&](unsigned frame) {
            marker.at(actor+96,position(marker.ram,sp-112));
            c.r[31].w[0]=sweep_pc;
            marker.walk.after_sweep(c,marker.ram,frame);
        };
        commit(40);
        const auto *goal=marker.walk.destination();
        check(goal && distance(*goal,{28,0,42})<.05,"marker followed the actor instead of the selected floor");
        marker.ready(41);c=marker.move();
        check(marker.walk.drive(c,marker.ram,41),"last step");
        commit(41);
        check(!marker.walk.destination(),"marker survived the arrival tick");
        marker.ready(42);
        check(marker.capture(42)&&marker.click(42,false,5,8,24),"second marker pick");
        c=marker.move();
        check(marker.walk.drive(c,marker.ram,42),"second step");commit(42);
        check(marker.walk.destination(),"second marker missing");
        marker.ready(43); // an authored update which bypasses movement
        marker.ready(44);c=marker.move();
        check(!marker.walk.drive(c,marker.ram,44),"resumed an interrupted movement after control returned");
    }
    {
        Fixture resized;
        resized.ready(50);
        at1::camera::publish_x_scale(.5f);
        check(resized.capture(50,true),"ultrawide presented camera");
        at1::camera::publish_x_scale(1.f);
        check(resized.click(50,true,5,38,24,.5),"click uses the presented ultrawide chart");
        c=resized.move();check(resized.walk.drive(c,resized.ram,50),"ultrawide click drives");
        check(position(resized.ram,sp-112)[0]>26,"using 16:9 or the current chart would walk left");
        at1::camera::publish_x_scale(.75f);
    }
    {
        Fixture wide;
        wide.at(actor+96,{105,0,20});
        for (unsigned x=1;x<3;++x) {
            wide.ram[grid_cells+x*8]=1;
            wide.put(grid_cells+x*8+4,records);
        }
        wide.put(camera+1008,Fixture::as_int(persp[12]-105*512));
        wide.ready(65);check(wide.capture(65,true),"wide endpoint camera");
        check(wide.click(65,true,5,10,20,.75,105),"click on the left side beyond the classic chart");
        c=wide.move();
        check(wide.walk.drive(c,wide.ram,65)&&position(wide.ram,sp-112)[0]<105,"walk towards the wide left edge");
        wide.at(actor+96,position(wide.ram,sp-112));
        c.r[31].w[0]=sweep_pc;
        wide.walk.after_sweep(c,wide.ram,65);
        wide.ready(66);check(wide.capture(66,true),"acknowledge the next wide original");
        check(wide.click(66,true,5,200,20,.75,105),"displayed visual camera selects the wide right side");
        c=wide.move();
        check(wide.walk.drive(c,wide.ram,66)&&position(wide.ram,sp-112)[0]>position(wide.ram,actor+96)[0],
              "retarget the wide right edge");
    }
    {
        Fixture moving;
        moving.ready(70);check(moving.capture(70),"mixed left camera");
        moving.ready(71);
        moving.put(camera+1008,Fixture::as_int(persp[12]+3*512));
        check(moving.capture(71),"mixed right camera");
        check(moving.click(71,false,5,28,71,.75),"displayed visual camera owns the ray");
        for (std::uint64_t frame=71;frame<=73;++frame) {
            if(frame!=71)moving.ready(frame);
            c=moving.move();
            check(moving.walk.drive(c,moving.ram,frame),"committed route continues without further Present ACK");
            moving.at(actor+96,position(moving.ram,sp-112)); // portable substitute for a successful stock sweep
            c.r[31].w[0]=sweep_pc;
            moving.walk.after_sweep(c,moving.ram,frame);
        }
        moving.walk.revoke_picture();
        moving.ready(74);c=moving.move();
        check(!moving.walk.drive(c,moving.ram,74),"explicit picture revocation cancels the route");

        moving.at(actor+96,{26,0,24});
        moving.ready(79);check(moving.capture(79),"left before camera discontinuity");
        moving.ready(80);
        moving.put(camera+1008,Fixture::as_int(persp[12]+27*512));
        check(moving.capture(80),"right after camera discontinuity");
        const auto displayed=moving.displayed;
        moving.displayed.generation=2;
        check(!moving.click(80,false,5,35,42),"camera generation mismatch rejects a stale visual receipt");
        moving.displayed=displayed;
        moving.displayed.source_sample+=2; // Renderer advanced the same camera after the EE capture.
        for(unsigned f=81;f<=87;++f)moving.ready(f);
        moving.displayed.matrix[12]=persp[12]+9*512; // actual visual camera lies between two source poses
        check(moving.click(80,false,5,35,42,.75,-9),"rendered camera ray is independent of endpoint disagreement");
        moving.displayed=displayed;
        check(moving.click(80,false,5,35,42),"right original alone remains clickable");
    }
    Fixture redirected;
    redirected.ready(60);check(redirected.capture(60),"retarget camera");
    check(redirected.click(60)&&redirected.click(60,false,5,9,23),"new click before tick");
    c=redirected.move();check(redirected.walk.drive(c,redirected.ram,60),"retarget drive");
    check(position(redirected.ram,sp-112)[0]<26,"second click supersedes direction");
    redirected.walk.stop();
    redirected.ready(61);c=redirected.move();
    check(!redirected.walk.drive(c,redirected.ram,61),"right-click stop primitive");
    {
        Fixture far;
        for(unsigned z=0;z<10;++z) for(unsigned x=0;x<10;++x) far.floor(x,z);
        far.put(camera+1008,Fixture::as_int(persp[12]-700*512));
        far.ready(100);check(far.capture(100),"long walk camera");
        check(far.click(100,false,5,700,700,1,700),"distant visible destination");
        const auto steps=far.follow(100);
        check(steps>=79 && steps<=81 && distance(position(far.ram,actor+96),{700,0,700})<1,
              "long diagonal reaches the selected floor at the same run speed as a cardinal");
    }
    {
        Fixture gap;
        // A connected row exists to one side. The click must not steer
        // towards it, even when a direct movement candidate is blocked.
        for(unsigned x=0;x<3;++x) gap.floor(x,1);
        gap.floor(2,0);
        gap.put(camera+1008,Fixture::as_int(persp[12]-120*512));
        gap.ready(110);
        check(gap.capture(110)&&gap.click(110,false,5,170,24,1,120),"target beyond missing cell");
        auto motion=gap.move();
        check(gap.walk.drive(motion,gap.ram,110),"direct movement");
        const auto candidate=position(gap.ram,sp-112);
        check(std::abs(candidate[0]-38)<.01 && std::abs(candidate[2]-24)<.01,
              "floor gap must not divert a click to a different corridor");
        motion.r[31].w[0]=sweep_pc;
        gap.walk.after_sweep(motion,gap.ram,110);
        gap.ready(111);motion=gap.move();
        check(!gap.walk.drive(motion,gap.ram,111),"blocked sweep stops without a detour");
    }
    for(const auto [address,value]: {std::pair{0xadea28u,0xffff0020u},std::pair{0xadea30u,0x2000u}}) {
        Fixture input;
        input.put(0xadea28,0xffff0000u);
        input.ready(70);check(input.capture(70)&&input.click(70),"manual button competition goal");
        input.put(address,value);c=input.move();
        check(manual(c,input.ram)&&!input.walk.drive(c,input.ram,70)&&!c.r[2].d[0],"held button or pressed edge wins");
        check(View(input.ram).u32(address)==value,"manual buttons unchanged");
        input.put(0xadea28,0xffff0000u);input.put(0xadea30,0);
        input.ready(71);c=input.move();
        check(!manual(c,input.ram)&&!input.walk.drive(c,input.ram,71),"release cannot replay old goal");
        input.ready(72);check(input.capture(72)&&input.click(72),"fresh click after release");
        c=input.move();check(input.walk.drive(c,input.ram,72),"fresh goal drives after release");
    }
    std::cout<<"PASS field source/present provenance, semantic step and cancel guards\n";
}
