#include "native_model_direct_fixture.hpp"

ps2::gs::native_model_ordered::Packet retail(const direct_fixture::direct::Shape &,
    const direct_fixture::Matrix &,const direct_fixture::Matrix &,const direct_fixture::Words &);

int main() {
    using namespace direct_fixture;
    try {
        const auto owned=draw();
        // Execute the production render admission itself. Only its terminal
        // target append is controlled here; GPU recording is checked by the
        // separate Vulkan witness with the same immutable source work.
        ps2::gs::State admitted{};
        auto &ctx=admitted.ctx[0];
        ctx.frame=(std::uint64_t(ps2::gs::PSMCT24)<<24)|(10ull<<16);
        ctx.zbuf=10ull<<24;ctx.test=0x50000;ctx.alpha=0x44;
        ctx.xyoffset=1728ull*16 | (1824ull*16<<32);
        ctx.scissor=639ull<<16 | 447ull<<48;
        admitted.colclamp=1;
        ps2::gs::g_state=admitted;
        check(ps2::gs::draw_native_model(owned) && ps2::gs::gpu::model_target_calls==1,"admitted source material rejected");
        const auto denied=[&](auto edit) {
            ps2::gs::g_state=admitted;edit(ps2::gs::g_state);
            const auto before=ps2::gs::gpu::model_target_calls;
            check(!ps2::gs::draw_native_model(owned) && before==ps2::gs::gpu::model_target_calls,"unsupported material reached native target");
        };
        denied([](auto &s){s.ctx[0].frame^=1ull<<24;}); // destination alpha format
        denied([](auto &s){s.ctx[0].frame|=1ull<<32;}); // partial RGB mask
        denied([](auto &s){s.ctx[0].zbuf^=8ull<<24;}); // different depth encoding
        denied([](auto &s){s.ctx[0].zbuf|=1ull<<32;}); // no depth writes
        denied([](auto &s){s.ctx[0].test=0x10000;}); // Z NEVER
        denied([](auto &s){s.ctx[0].test=0x30000;}); // Z ALWAYS
        denied([](auto &s){s.ctx[0].test=0x70000;}); // Z GREATER loses ties
        denied([](auto &s){s.ctx[0].test|=0x4000;}); // DATE
        denied([](auto &s){s.ctx[0].test|=1;}); // alpha NEVER
        denied([](auto &s){s.ctx[0].alpha=0x48;});
        denied([](auto &s){s.pabe=1;});
        denied([](auto &s){s.colclamp=0;});
        denied([](auto &s){s.scanmsk=1;});
        denied([](auto &s){s.ctx[0].fba=1;});
        denied([](auto &s){s.ctx[0].scissor^=1ull<<16;});
        denied([](auto &s){s.ctx[0].xyoffset+=16;});
        ps2::gs::g_state=admitted;ps2::gs::gpu::model_target_accept=false;
        check(!ps2::gs::draw_native_model(owned),"target refusal lost");
        ps2::gs::gpu::model_target_accept=true;
        std::vector<ordered::Packet> original{control(0),retail(shape(),camera(),identity(),guard()),control(1)};
        check(ordered::verify(original,owned),"retail packet witness");
        struct Result {
            ps2::gs::State state{};
            std::array<std::uint64_t,128> writes{};
            unsigned kicks{},native{};
        };
        const auto run=[&](unsigned choice) {
            fresh(0);
            std::memset(&ps2::gs::g_state,0,sizeof ps2::gs::g_state);
            ps2::gs::g_state.prmodecont=1;
            ps2::gs::g_state.colclamp=1;
            ps2::gs::gpu::model_raster_kicks=0;
            std::fill_n(ps2::gs::g_writes,128,0u);
            Result result;
            const auto replay=[](const ordered::Packet &p) {
                ps2::gif::render(p.path,p.bytes.data(),unsigned(p.bytes.size()/16));
            };
            if (!choice) {
                for (const auto &p:original) replay(p);
            } else {
                ordered::Capture capture;
                at1::scene_transport::Ticket ticket{};
                const at1::scene_transport::Stamp stamp{4,9};
                check(ordered::pending.try_publish(stamp,direct::Draw{owned},[&](auto t) noexcept {ticket=t;return true;})==
                    at1::scene_transport::Publish::queued,"ordered work publish");
                const auto stage=[&](const auto &) {
                    if (choice==2) return false;
                    check(ps2::gs::gpu::model_raster_kicks==0,"source raster happened before native acceptance");
                    ++result.native; return true;
                };
                capture.marker({ticket,ordered::Kind::begin,0},stamp,true,stage,replay);
                for (const auto &p:original) check(capture.packet(p.path,p.bytes.data(),unsigned(p.bytes.size()/16),unsigned(p.bytes.size()),replay),"capture source packet");
                capture.marker({ticket,choice==3 ? ordered::Kind::cancel : ordered::Kind::end,0},stamp,true,stage,replay);
                check(!capture.active(),"capture release");
            }
            check(ps2::gif::native_ui_render_ready(),"source GIF path retained active");
            result.state=ps2::gs::g_state; result.kicks=ps2::gs::gpu::model_raster_kicks;
            std::copy_n(ps2::gs::g_writes,128,result.writes.begin());
            return result;
        };
        const auto old=run(0),cut=run(1),refused=run(2),cancelled=run(3);
        check(old.kicks==2 && cut.kicks==0 && cut.native==1,"actual source primitive retirement");
        check(refused.kicks==old.kicks && !refused.native && cancelled.kicks==old.kicks && !cancelled.native,"refusal raster lost");
        for (const auto *other:{&cut,&refused,&cancelled}) {
            check(!std::memcmp(&old.state,&other->state,sizeof old.state),"GS source state changed");
            for (unsigned reg=0;reg<128;++reg) {
                if (reg==4 || reg==12) continue;
                check(old.writes[reg]==other->writes[reg],"GS register write side effect changed");
            }
            check(old.writes[4]+old.writes[12]==other->writes[4]+other->writes[12],"GS vertex writes disappeared");
        }
        check(old.writes==refused.writes && old.writes==cancelled.writes,"fallback ADC mutation");
        std::cout<<"pinned source VU + production GIF/GS: 2 -> 0 raster kicks after native acceptance; identical state, refusal and cancellation replay OK\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
}
