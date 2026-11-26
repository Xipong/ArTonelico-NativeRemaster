#include "native_model_direct_fixture.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_model_transport.hpp"
#include "gs/authored_scene.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"

namespace ps2::gs {
struct Event {
    unsigned kind{};
    native_model_ordered::Packet packet;
};
std::vector<Event> events;
State g_state{};
struct { unsigned id{}; } g_title_capture,g_new_game_band,g_new_game_capture,g_fmv_capture;
struct { bool image{}; } g_new_game_scratch;
bool g_new_game_pair_capture{};
bool native_sprite_ready() { return true; }
namespace trace { std::uint64_t g_frame=4; }
bool accept_model=true;
bool draw_native_model(const at1_native_model_direct::Draw &draw) {
    direct_fixture::check(draw.vertices==direct_fixture::draw().vertices,"source-owned model changed");
    if (!accept_model) return false;
    events.push_back({queue::kNativeModel,{}});
    return true;
}
}
namespace ps2::gif {
bool native_ui_render_ready() { return true; }
void render(unsigned path,const std::uint8_t *data,unsigned qwc) {
    gs::events.push_back({gs::queue::kGif,{path,{data,data+qwc*16}}});
}
/* ACTUAL_SIDE_RENDER */
}
namespace ps2::gs {
/* ACTUAL_BOUNDARIES */
void drain() {
    queue::role()=queue::Role::Render;
    queue::Header h{};
    const std::uint8_t *payload{};
    while (queue::render().peek(h,payload)) {
/* ACTUAL_RENDER_PREFIX */
        switch(h.type) {
/* ACTUAL_SIDE_READER */
        case queue::kGif: gif::render(h.arg0,payload,h.arg1);break;
        default: direct_fixture::check(false,"unexpected terminal queue item");
        }
        queue::render().pop(h);
    }
}
}

int main() { try {
    using namespace direct_fixture;
    using namespace ps2;
    namespace bus=gs::queue;
    namespace atlas=atlas_dma;
    bus::render().start(1<<16);
    gs::authored_scene::layout=9;
    atlas::side_consumer=[](const gs::State &,std::span<const atlas::SideQuad> sides) {
        check(sides.size()==1 && sides[0].strip[0].x16==123,"side metadata changed");
        gs::events.push_back({bus::kQmapSides,{}});
    };
    atlas::SideQuad side{};side.strip[0].x16=123;
    atlas::WireBuffer side_storage;
    const auto side_wire=atlas::side_only::encode(atlas::epoch.load(),{&side,1},side_storage);
    check(!side_wire.empty(),"side metadata refused");
    const auto post=[&](bus::Type type,unsigned arg0,unsigned arg1,const void *data,unsigned bytes) {
        bus::role()=bus::Role::Emulation;
        bus::render().post(type,arg0,arg1,data,bytes);
    };
    const auto post_side=[&] {post(bus::kQmapSides,0,0,side_wire.data(),unsigned(side_wire.size()));};
    const auto post_packet=[&](const ordered::Packet &p) {
        post(bus::kGif,p.path,unsigned(p.bytes.size()/16),p.bytes.data(),unsigned(p.bytes.size()));
    };
    const auto post_marker=[&](ordered::Marker m) {post(bus::kNativeModel,0,0,&m,sizeof m);};
    const auto original=packets(draw());
    for (unsigned scenario=0;scenario<6;++scenario) {
        check(bus::render().empty() && !ordered::capture.active(),"previous capture leaked");
        gs::events.clear();gs::accept_model=scenario!=1;
        post_side();gs::drain();
        check(gs::events.size()==1 && gs::events[0].kind==bus::kQmapSides,"unprotected side work lost");
        gs::events.clear();
        ordered::transport::Ticket ticket{};
        check(ordered::pending.try_publish({4,9},draw(),[&](auto t) noexcept {ticket=t;return true;})==
            ordered::transport::Publish::queued,"native work publish");
        post_marker({ticket,ordered::Kind::begin,0});post_packet(original[0]);gs::drain();
        check(ordered::capture.active() && gs::events.empty(),"prefix was not held");
        check(!gs::qmap_side_only_ready(),"model capture permits side-only draw");
        post_side();gs::drain();
        check(ordered::capture.active() && gs::events.empty(),"side-only metadata terminated model capture");
        auto expected=original;
        if (scenario==2) expected[1].bytes[5*16]^=1; // independent RGBA mismatch
        if (scenario==5) {
            const ordered::Packet foreign{3,std::vector<std::uint8_t>(16,0x55)};
            post_packet(foreign);gs::drain();
            check(!ordered::capture.active() && gs::events.size()==2,"foreign GIF did not cancel before execution");
            check(gs::events[0].packet.bytes==original[0].bytes && gs::events[1].packet.bytes==foreign.bytes,
                  "foreign work overtook the original prefix");
            expected.insert(expected.begin()+1,foreign);
        }
        post_packet(scenario==2 ? expected[1] : original[1]);post_packet(original[2]);
        post_marker({ticket,scenario==3 ? ordered::Kind::cancel : ordered::Kind::end,scenario==4 ? 1u : 0u});
        gs::drain();
        check(!ordered::capture.active() && gs::qmap_side_only_ready(),"capture did not release");
        const bool accepted=scenario==0;
        if (accepted) {
            check(ordered::verify(expected,draw(),true),"accepted source suppression");
            check(gs::events[0].kind==bus::kNativeModel,"original replay preceded native acceptance");
        }
        check(gs::events.size()==expected.size()+unsigned(accepted),"native acceptance or original work count changed");
        for (unsigned i=0;i<expected.size();++i) {
            const auto &actual=gs::events[i+unsigned(accepted)];
            check(actual.kind==bus::kGif && actual.packet.path==expected[i].path && actual.packet.bytes==expected[i].bytes,
                  "ordered replay bytes changed");
        }
        post_side();gs::drain();
        check(gs::events.back().kind==bus::kQmapSides,"following side metadata lost");
    }
    std::cout<<"production queue observer order: side-only work preserves model capture; acceptance, target/source refusal, cancel, blocked end and foreign GIF replay OK\n";
} catch (const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;} }
