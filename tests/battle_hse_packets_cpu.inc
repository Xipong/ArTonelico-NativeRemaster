#include "at1_scene_capture.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_q38_source.hpp"
#include "at1_caption_transport.hpp"
#include "dma_fixture_boundaries.hpp"

namespace bp=ps2::at1_battle_pointer;
namespace sc=ps2::at1_scene_capture;
constexpr unsigned battle=0x1531d60, actor=0x1611c40, ctx=0xd01850, writer=0xade9c0;
constexpr unsigned stack=0x1fe5800, scratch=kScratchpadBase+8192;
void check(bool ok, const char *msg){if(!ok)throw std::runtime_error(msg);}
void retail_thunk(Cpu&,unsigned,unsigned);
void actor_draw(Cpu&,unsigned,unsigned);
void body_draw(Cpu&,unsigned,unsigned);
void sprite_gate(Cpu&,unsigned,unsigned);
void sprite_draw(Cpu&,unsigned,unsigned);
void project(Cpu&,unsigned,unsigned);
void sin_source(Cpu&,unsigned,unsigned);
void cos_source(Cpu&,unsigned,unsigned);
void abs_source(Cpu&,unsigned,unsigned);
void reduce_source(Cpu&,unsigned,unsigned);
void sin_kernel(Cpu&,unsigned,unsigned);
void cos_kernel(Cpu&,unsigned,unsigned);

sc::BattleHsePacketObserver observer;
std::vector<sc::BattleHsePacket> packets;
enum class Mode {off, actual, foreign, bad_tag, bad_xyz, interleaved};
Mode mode;
std::uint64_t frame;
unsigned reservations,tails,thunk_returns;
unsigned desktop_body_callbacks;
namespace ps2::at1_desktop_pointer {
struct Session {
    void battle_observe(Cpu &,bp::Seam seam,std::span<const std::uint8_t>){
        check(seam==bp::Seam::body_enter||seam==bp::Seam::body_renderer||seam==bp::Seam::body_drawn,
              "observation-only seam reached desktop dispatcher");
        ++desktop_body_callbacks;
    }
};
Session &session(){static Session s;return s;}
}
const auto host_observe = /* PRODUCTION DISPATCH */;

void observe(Cpu &c,bp::Seam seam){
    if(seam==bp::Seam::hse_thunk_return)++thunk_returns;
    if(mode==Mode::off){host_observe(c,seam);return;}
    if(seam==bp::Seam::body_enter){
        auto same=c;
        if(mode==Mode::foreign)same.r[31].d[0]=0x1b5294;
        host_observe(same,seam);
        check(observer.actor_enter(same,frame)==(mode!=Mode::foreign),"unexpected actor admission");
    }else if(seam==bp::Seam::body_renderer){
        host_observe(c,seam);
        check(observer.renderer_enter(c,frame)==(mode!=Mode::foreign),"unexpected renderer admission");
    }else if(seam==bp::Seam::hse_reserve_a||seam==bp::Seam::hse_reserve_b){
        host_observe(c,seam);
        const bool admitted=observer.reserve(c,frame,seam==bp::Seam::hse_reserve_a?0x12820c:0x1285c0);
        check(admitted==(mode!=Mode::foreign),"unexpected reservation admission");
        ++reservations;
    }else if(seam==bp::Seam::body_drawn){
        const auto p=c.r[12].w[0];
        const bool first=tails++==0;
        if(first && (mode==Mode::bad_tag || mode==Mode::bad_xyz || mode==Mode::interleaved))
            check(reservations==1 && p>=kScratchpadBase && p-kScratchpadBase<=kScratchpadSize-176,
                  "first tail is not an emitted packet");
        if(first && mode==Mode::bad_tag)PS2_SPR[p-kScratchpadBase]^=1;
        if(first && mode==Mode::bad_xyz)PS2_SPR[p-kScratchpadBase+64]^=1;
        if(first && mode==Mode::interleaved){
            const auto old=ld32(p+56); // untouched padding lane; contents restored
            st32(p+56,old^1u);st32(p+56,old);
        }
        host_observe(c,seam);
        sc::BattleHsePacket out{};out.actor=42;
        const auto accepted=observer.finish(c,frame,out);
        if(first && mode==Mode::bad_tag)PS2_SPR[p-kScratchpadBase]^=1;
        if(first && mode==Mode::bad_xyz)PS2_SPR[p-kScratchpadBase+64]^=1;
        if(!accepted){check(out.actor==42,"refusal published output");return;}
        check(out.actor==actor && out.battle==battle && !out.actor_id && out.side==1 && out.source_frame==frame,
              "wrong attack target owner");
        check(out.scratch_unchanged() && out.scratch_offset==p-kScratchpadBase && out.part==c.r[19].w[0] &&
              std::memcmp(out.packet.data(),PS2_SPR+out.scratch_offset,out.packet.size())==0,
              "wrong value-owned packet");
        packets.push_back(out);
        check(!observer.finish(c,frame,out),"duplicate tail issued another receipt");
    }else if(seam==bp::Seam::hse_thunk_return){
        host_observe(c,seam);
        observer.clear();
    }else{
        throw std::runtime_error("unknown battle seam");
    }
}

namespace at1::model_transport {
struct Sender {bool running()const{return false;}int payload(unsigned,std::span<const std::uint8_t>){return 0;}} sender;
}
namespace ps2 {
namespace ee::live {bool has_loaded_libraries(){return false;}}
namespace vif {void transfer(int,const std::uint8_t *,unsigned){throw std::runtime_error("unexpected VIF");}}
namespace at1_hse_dma_hooks {bool active=false;void observe_dma(unsigned,std::span<const std::uint8_t>,bool,bool){}}
namespace gif {
std::vector<unsigned char> ordered;
unsigned transfers;
void transfer(int path,const std::uint8_t *data,unsigned qwc){
    check(path==3,"DMA changed GIF path");++transfers;ordered.assign(data,data+qwc*16);
}
void transfer_hse(const std::uint8_t *data,unsigned qwc,std::span<const at1_scene_capture::hse_gif::Claim>) {
    transfer(3,data,qwc); // controlled GIF boundary; the real consumer has its own regression
}
void transfer_native(const at1::native_packets::Message &){throw std::runtime_error("HSE became a native caption claim");}
void transfer_scene(const at1_scene_provenance::Message &){throw std::runtime_error("HSE became a world sprite claim");}
void transfer_atlas(const atlas_dma::Message &){throw std::runtime_error("HSE became a RAM atlas claim");}
void transfer_q38(const std::uint8_t *,unsigned,const q38_source::Receipt &){throw std::runtime_error("HSE became a Q38 claim");}
}
namespace dmac_fixture {
struct Channel {unsigned chcr=1,sadr=0;}g_ch[10];
const std::uint8_t *source(unsigned address){return (address&0x80000000u)?g_spr+(address&16383u):g_ram+(address&(kRamSize-16));}
void model_marker(int) {throw std::runtime_error("unexpected model VIF");}
/* PRODUCTION DMA */
}
namespace lifecycle_fixture {
bool g_halted=false,g_state_request=false;
std::atomic<bool> g_state_operation{false};
namespace kernel {bool pending=false;bool must_unwind(){return pending;}}
void run_due_events(){}
void refill(Cpu &){}
/* PRODUCTION PREEMPT */
}
}

// All sprite/component selection, original VU projection, scratch reservation
// and stores run natively. GS state/texture services, shadow and attachments
// are controlled outside the body witness. Unknown renderer routes trap.
namespace ps2 {
void unit_0035(Cpu &c,unsigned e,unsigned d){
    if(e==134){actor_draw(c,0,d);return;}
    if(e!=150&&e!=194&&e!=196&&e!=167&&e!=309)throw std::runtime_error("foreign actor service");
    c.pc=c.r[31].w[0];
}
void unit_0036(Cpu &c,unsigned e,unsigned d){check(e==339,"foreign body");body_draw(c,0,d);}
void unit_0009(Cpu &c,unsigned e,unsigned d){
    if(e==198){sprite_gate(c,0,d);return;}
    check(e==200,"foreign sprite route");sprite_draw(c,0,d);
}
void unit_000A(Cpu &c,unsigned e,unsigned d){check(e==54,"foreign projector");project(c,0,d);}
void unit_0003(Cpu &c,unsigned e,unsigned){
    if(e!=231&&e!=92&&e!=108&&e!=209&&e!=249&&e!=175&&e!=227&&e!=225)
        throw std::runtime_error("foreign GS service "+std::to_string(e));
    c.pc=c.r[31].w[0];
}
void unit_003B(Cpu &c,unsigned e,unsigned){
    check(e==377||e==380||e==383,"foreign attachment service");c.pc=c.r[31].w[0];
}
void unit_0081(Cpu &c,unsigned e,unsigned){
    check(e==100,"foreign texture override");set32(c.r[2],0);c.pc=c.r[31].w[0];
}
void unit_0090(Cpu &,unsigned,unsigned){throw std::runtime_error("unknown alternate sprite service");}
void unit_0001(Cpu &,unsigned,unsigned){throw std::runtime_error("unexpected scratch flush");}
void unit_001F(Cpu &,unsigned,unsigned){throw std::runtime_error("unexpected alternate body renderer");}
void unit_00B2(Cpu &c,unsigned e,unsigned d){
    if(e==278){sin_source(c,0,d);return;}
    if(e==286){abs_source(c,0,d);return;}
    check(e==287,"foreign sprite trigonometry");cos_source(c,0,d);
}
void unit_00B3(Cpu &c,unsigned e,unsigned d){
    if(e==171){reduce_source(c,0,d);return;}
    if(e==327){sin_kernel(c,0,d);return;}
    check(e==362,"foreign sprite trig kernel");cos_kernel(c,0,d);
}
}

// ORIGINAL PRODUCER

Cpu run(const char *input,Mode selected){
    std::ifstream source(input,std::ios::binary);
    source.read(reinterpret_cast<char*>(g_ram),kRamSize);
    source.read(reinterpret_cast<char*>(g_spr),kScratchpadSize);
    check(bool(source) && source.peek()==EOF,"bad fixture extent");
    check(ld32(0x863dd0)==battle && ld32(ctx)==writer && ld32(actor+32)==1 && !ld32(actor+36),
          "retained attack owner changed");
    const auto target=battle+0xcce70;
    check(ld16(target+104)==(frame==28204?1:0),"retail target commit snapshot");
    if(frame==28204)check(ld16(target+88)==0,"wrong committed target");
    // Reserve empty capacity and a private stack within the fixture; do not
    // install a savestate, alter the actor/resource/projection or schedule EE.
    st32(writer,frame==28000?scratch:scratch-8192);st32(writer+48,0);
    mode=selected;reservations=tails=thunk_returns=desktop_body_callbacks=0;packets.clear();observer.clear();
    sc::configure(mode!=Mode::off, +[] {return frame;});
    Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[5].w[0]=actor;
    c.r[29].w[0]=stack;c.r[31].d[0]=0x12f3a0;c.vu0.vf[0].f[3]=1;
    retail_thunk(c,0,0);
    check(thunk_returns==1&&desktop_body_callbacks>=2,"missing or duplicated callback dispatch");
    observer.clear();
    check(c.pc==0x12f3a0 && c.r[29].w[0]==stack && c.budget>0,"retail draw did not return");
    return c;
}

void report(const char *root,const std::string &mode){
    const auto path=std::string(root)+"/"+std::to_string(frame)+"-"+mode+".json";
    auto *file=std::fopen(path.c_str(),"wb");check(file,"cannot open report");
    check(sc::write_report(file),"cannot write report");check(!std::fclose(file),"cannot close report");
}

void deliver(unsigned bank,unsigned qwc){
    const auto *data=g_spr+bank;
    const std::vector<unsigned char> expected(data,data+qwc*16);
    gif::transfers=0;
    dmac_fixture::deliver(2,0x80000000u|bank,qwc);
    check(gif::transfers==1&&gif::ordered==expected,"original ordered DMA delivery changed");
}

int main(int argc,char **argv){try{
    check(argc==4,"raw 28000/28204 RAM, SPR and report dir required");bp::set_hooks({observe,nullptr});
    for(int i=1;i<3;++i){
        frame=i==1?28000:28204;
        const auto baseline=run(argv[i],Mode::off);
        report(argv[3],"off");
        const std::vector<unsigned char> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
        for(auto control:{Mode::actual,Mode::foreign,Mode::bad_tag,Mode::bad_xyz,Mode::interleaved}){
            const auto cpu=run(argv[i],control);
            check(std::memcmp(&baseline,&cpu,sizeof cpu)==0 && std::equal(ram.begin(),ram.end(),g_ram) &&
                  std::equal(spr.begin(),spr.end(),g_spr),"observation changed final CPU/RAM/SPR");
            check(reservations>0 && tails>=reservations,"actual writer missing");
            if(control==Mode::foreign){check(packets.empty(),"foreign caller acquired owner");report(argv[3],"foreign");continue;}
            check(packets.size()==reservations-(control!=Mode::actual),"bad/interleaved packet admission");
            if(control!=Mode::actual){
                report(argv[3],control==Mode::bad_tag?"bad-tag":control==Mode::bad_xyz?"bad-xyz":"producer-aba");
                continue;
            }
            const auto owned=packets.front();
            check(owned.scratch_unchanged(),"adjacent packets must not revoke the witness");
            const unsigned bank=owned.scratch_offset/8192*8192;
            const unsigned qwc=(packets.back().scratch_offset+176-bank)/16;
            Cpu refill_cpu{};
            check(!lifecycle_fixture::preempt(refill_cpu),"refill unexpectedly unwound");
            deliver(bank,qwc);
            deliver(bank,qwc); // same data cannot acquire a second ownership row
            report(argv[3],"matched");
            const auto before=ld8(kScratchpadBase+owned.scratch_offset);
            st8(kScratchpadBase+owned.scratch_offset,before^1u);
            check(packets.front().packet[0]==before,"receipt aliases scratchpad");
            st8(kScratchpadBase+owned.scratch_offset,before);
            check(!owned.scratch_unchanged(),"post-tail ABA write did not revoke handoff");
            for(const auto &r:packets){
                unsigned descriptor=2166136261u;
                for(unsigned j=0;j<28;++j)descriptor=(descriptor^ld8(r.part+j))*16777619u;
                std::cout<<"{\"frame\":"<<r.source_frame<<",\"ordinal\":"<<r.ordinal<<",\"part\":"<<r.part
                    <<",\"descriptor\":"<<descriptor<<",\"cel\":"<<r.cel<<",\"site\":"<<r.writer_pc<<"}\n";
            }
        }
        for(const auto *variant:{"unmatched","tail-aba","short","interleaved-dma","reset","frame","unwind"}){
            run(argv[i],Mode::actual);
            const auto &first=packets.front();const unsigned bank=first.scratch_offset/8192*8192;
            const auto qwc=(packets.back().scratch_offset+176-bank)/16;
            const auto at=first.scratch_offset+56;
            const auto value=g_spr[at];
            const std::string test=variant;
            if(test=="unmatched")g_spr[at]^=1;
            if(test=="tail-aba"){st8(kScratchpadBase+at,value^1);st8(kScratchpadBase+at,value);}
            if(test=="short")deliver(bank,1);
            if(test=="reset")sc::retire_for_guest_reset();
            if(test=="unwind"){
                Cpu unwind_cpu{};lifecycle_fixture::kernel::pending=true;
                check(lifecycle_fixture::preempt(unwind_cpu),"unwind not reported");
                lifecycle_fixture::kernel::pending=false;
            }
            if(test=="frame")++frame;
            if(test=="interleaved-dma")dmac_fixture::g_ch[2].chcr=9;
            deliver(bank,qwc);
            dmac_fixture::g_ch[2].chcr=1;
            if(test=="frame")--frame;
            g_spr[at]=value;
            deliver(bank,qwc); // first attempt was terminal even when bytes now match
            report(argv[3],variant);
        }
    }
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
