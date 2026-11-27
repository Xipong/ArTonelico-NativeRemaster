// Fault one allocation at a named boundary; later fallback allocations work.
namespace allocation_failure { long after=-1; std::size_t watched_size=0, watched_calls=0; }
[[gnu::noinline]] void *operator new(std::size_t bytes) {
    if(bytes==allocation_failure::watched_size) ++allocation_failure::watched_calls;
    if(allocation_failure::after>=0 && allocation_failure::after--==0) {
        allocation_failure::after=-1; throw std::bad_alloc();
    }
    if(auto *p=std::malloc(bytes ? bytes : 1))return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p,std::size_t) noexcept { std::free(p); }
void *operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete[](void *p,std::size_t) noexcept { std::free(p); }

namespace {
namespace atlas=ps2::atlas_dma;
constexpr unsigned display=0x1000000;
constexpr std::array<std::uint64_t,8> side_stream{
    0x1000000000008001,1,0x1234,0,0x1000000000008001,1,0x5678,0};
constexpr unsigned side_qwc=sizeof(side_stream)/16;
using SideEvent=std::tuple<unsigned,unsigned,unsigned,std::size_t>;
std::vector<SideEvent> side_events;
std::vector<std::size_t> side_batches;
std::vector<unsigned> side_upload_positions;
unsigned rgba(unsigned id) { return 0x40804020u^id; }
void consume_sides(const ps2::gs::State &,std::span<const atlas::SideQuad> quads) {
    check(!quads.empty() && quads.size()<=atlas::side_batch_size);
    side_batches.push_back(quads.size());
    for(const auto &q:quads) {
        const auto id=q.strip[0].x16;
        check(q.rgba==rgba(id) && q.tex0==0x1020u+id && q.context==(id&1u));
        side_events.emplace_back(id,q.rgba,q.offset,ps2::gs::writes.size());
        side_upload_positions.push_back(ps2::gs::image_qwords);
    }
}
void fresh_sides(unsigned mode) {
    fresh(mode);atlas::reset_epoch();atlas::clear();atlas::sides::discard();
    atlas::side_consumer=consume_sides;atlas::side_only_publisher=ps2::gif::publish_side_only;
    side_events.clear();side_batches.clear();side_upload_positions.clear();
    ps2::dma_fixture::g_ch[2].chcr=1;
}
atlas::SideQuad side_quad(unsigned offset,unsigned id) {
    atlas::SideQuad q{};q.offset=offset;q.strip[0].x16=id;q.tex0=0x1020u+id;
    q.context=id&1u;q.rgba=rgba(id);return q;
}
void write_side_stream(unsigned bank) {
    ps2::scratch_revision::written(bank,sizeof side_stream);
    std::memcpy(ps2::g_spr+bank,side_stream.data(),sizeof side_stream);
}
void stage_sides(unsigned bank,unsigned offset,unsigned count,unsigned first=1) {
    for(unsigned i=0;i<count;++i)atlas::sides::stage(display,atlas::sides::scratch_base+bank,side_quad(offset,first+i));
}
void submit_sides(unsigned bank) {
    atlas::sides::arm(display,atlas::sides::scratch_base+bank,side_qwc);
    ps2::dma_fixture::deliver(2,atlas::sides::dma_base+bank,side_qwc);
}
void check_original() {
    check(ps2::gs::writes==std::vector<std::pair<unsigned,std::uint64_t>>{{1,0x1234},{1,0x5678}});
    check(ps2::gif::g_tags[3][0]==2 && !ps2::gif::g_paths[3].active);
}
atlas::Message side_message(unsigned count=17) {
    atlas::Message m{};m.epoch=atlas::epoch.load();m.qwc=side_qwc;m.side_count=count;
    std::memcpy(m.stream.data(),side_stream.data(),sizeof side_stream);
    for(unsigned i=0;i<count;++i)m.sides.push_back(side_quad(32,i+1));
    check(atlas::valid(m));return m;
}
auto &side_outbox(unsigned mode) {
    return mode==2?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
}
auto all_paths(const ps2::gif::Path (&paths)[4]) {
    return std::array{scan_state(paths[0]),scan_state(paths[1]),scan_state(paths[2]),scan_state(paths[3])};
}
auto state_bytes() {
    std::array<std::uint8_t,sizeof(ps2::gs::g_state)> bytes;
    std::memcpy(bytes.data(),&ps2::gs::g_state,bytes.size());return bytes;
}
void check_no_gif() {
    check(ps2::gs::writes.empty() && !ps2::gs::image_qwords);
    for(const auto &path:ps2::gif::g_tags)for(const auto count:path)check(!count);
}
atlas::WireBuffer empty_wire(unsigned count=33) {
    std::vector<atlas::SideQuad> sides;
    for(unsigned i=0;i<count;++i)sides.push_back(side_quad(0,i+1));
    atlas::WireBuffer storage;
    check(!atlas::side_only::encode(atlas::epoch.load(),sides,storage).empty());return storage;
}
void submit_empty_wire(unsigned mode,std::span<const std::uint8_t> wire,unsigned a=0,unsigned b=0) {
    if(mode)ps2::gs::queue::post(ps2::gs::queue::kQmapSides,a,b,wire.data(),unsigned(wire.size()));
    else ps2::gif::render_side_only_queued(wire.data(),unsigned(wire.size()));
}
unsigned throwing_batches{};
void throwing_consumer(const ps2::gs::State &state,std::span<const atlas::SideQuad> sides) {
    if(++throwing_batches==2)throw std::bad_alloc();
    consume_sides(state,sides);
}
}

int main(){try{
    // A later original submission ends only the unpublished empty frontier.
    // Appending another culled quad to that bank must not restore its proof.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}) {
        fresh_sides(mode);stage_sides(bank,0,17);
        const auto epoch=atlas::epoch.load();
        ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(side_stream.data()),2);
        check(!atlas::sides::pending.empty_frontier && atlas::sides::pending.count==17);
        stage_sides(bank,0,1,18);check(!atlas::sides::pending.empty_frontier && atlas::sides::pending.count==18);
        check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base+bank));
        flush();check(side_events.empty() && ps2::gs::writes.size()==1 && atlas::epoch.load()==epoch);
        stage_sides(bank,0,17);check(atlas::sides::pending.empty_frontier);
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base+bank));flush();
        check(side_events.size()==17);
    }
    // Processing older VU/render messages cannot invalidate a newer EE list.
    // The role guard precedes even reading the source-owned pending state.
    for(unsigned mode=1;mode<3;++mode) {
        fresh_sides(mode);
        ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(side_stream.data()),2);
        stage_sides(0,0,17);drain(true);check(atlas::sides::pending.empty_frontier);
        drain(false);check(atlas::sides::pending.empty_frontier);
        ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));flush();
        check(side_events.size()==17 && ps2::gs::writes.size()==1);
    }
    // The normal bank still has its exact original prefix and DMA frontier.
    // Empty-only invalidation must not disable that existing route.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}) {
        fresh_sides(mode);write_side_stream(bank);stage_sides(bank,32,17);
        ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(side_stream.data()),2);
        check(!atlas::sides::pending.empty_frontier);submit_sides(bank);flush();
        check(side_events.size()==17 && ps2::gs::writes.size()==3 && ps2::gif::g_tags[3][0]==3);
        for(unsigned i=0;i<17;++i)check(side_events[i]==SideEvent{i+1,rgba(i+1),32,2});
    }
    // The source's final empty bank has no DMA, parser walk or GIF prefix.
    // Own all quads before guest scratch and the producer's vector are reused.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned count:{1u,16u,17u,33u,257u}) {
        fresh_sides(mode);stage_sides(bank,0,count);
        ps2::gs::g_state.q=1.25f;ps2::gs::g_state.prim=0x155;
        ps2::gs::g_state.ctx[0].frame=0x210123;ps2::gs::g_state.ctx[1].test=0x40000;
        const auto state=state_bytes();const auto held=held_state();
        const auto paths=all_paths(ps2::gif::g_paths),scan=all_paths(ps2::gif::g_scan);
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base+bank));
        check(!atlas::sides::pending.count && !atlas::sides::armed());
        check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base+bank));
        if(mode) {
            auto &q=side_outbox(mode);check(q.size()==1 && q.front().type==ps2::gs::queue::kQmapSides);
            check(!q.front().arg0 && !q.front().arg1);
            check(q.front().bytes.size()==sizeof(atlas::side_only::Header)+count*sizeof(atlas::SideQuad));
            const auto wire=q.front().bytes;
            std::memset(ps2::g_spr+bank,0xa5,atlas::bank_bytes);
            for(auto &side:atlas::sides::pending.quads)side={};
            if(mode==2) {
                allocation_failure::watched_size=count*sizeof(atlas::SideQuad);allocation_failure::watched_calls=0;
                drain(true);allocation_failure::watched_size=0;
                check(!allocation_failure::watched_calls);
                check(ps2::gs::queue::render_messages.size()==1 && ps2::gs::queue::render_messages.front().bytes==wire);
            }
        }
        if(mode){allocation_failure::watched_size=count*sizeof(atlas::SideQuad);allocation_failure::watched_calls=0;}
        flush();
        if(mode){allocation_failure::watched_size=0;check(!allocation_failure::watched_calls);}
        check_no_gif();check(side_events.size()==count);
        for(unsigned i=0;i<count;++i)check(side_events[i]==SideEvent{i+1,rgba(i+1),0,0});
        check(side_batches.size()==(count+atlas::side_batch_size-1)/atlas::side_batch_size);
        check(state_bytes()==state && held_state()==held);
        check(all_paths(ps2::gif::g_paths)==paths && all_paths(ps2::gif::g_scan)==scan);
    }
    // An empty tail stays between the preceding and following real GS work,
    // including IMAGE uploads. It must never draw with the later CLUT/upload.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}) {
        const std::array<std::uint64_t,4> image{0x0800000000008001ull,0,0xfeedface,0xcafebeef};
        const auto *original=reinterpret_cast<const std::uint8_t*>(side_stream.data());
        const auto *upload=reinterpret_cast<const std::uint8_t*>(image.data());
        fresh_sides(mode);
        ps2::gif::transfer(3,upload,2);ps2::gif::transfer(3,original,2);
        stage_sides(bank,0,33);
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base+bank));
        ps2::gif::transfer(3,upload,2);ps2::gif::transfer(3,original+32,2);flush();
        check_original();check(ps2::gs::image_qwords==2 && ps2::gif::g_tags[3][2]==2);
        check(side_events.size()==33 && side_upload_positions==std::vector<unsigned>(33,1));
        for(unsigned i=0;i<33;++i)check(side_events[i]==SideEvent{i+1,rgba(i+1),0,1});
        const auto state=state_bytes();const auto held=held_state();
        const auto paths=all_paths(ps2::gif::g_paths),scan=all_paths(ps2::gif::g_scan);
        fresh_sides(mode);
        ps2::gif::transfer(3,upload,2);ps2::gif::transfer(3,original,2);
        ps2::gif::transfer(3,upload,2);ps2::gif::transfer(3,original+32,2);flush();
        check_original();check(ps2::gs::image_qwords==2 && ps2::gif::g_tags[3][2]==2);
        check(state_bytes()==state && held_state()==held);
        check(all_paths(ps2::gif::g_paths)==paths && all_paths(ps2::gif::g_scan)==scan);
    }
    // A final-list refusal is terminal. It cannot arm an unrelated later DMA.
    for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<9;++why) {
        fresh_sides(mode);stage_sides(0,why==4?16:0,17);
        if(why==0)atlas::reset_epoch();
        if(why==3)atlas::sides::arm(display,atlas::sides::scratch_base,1);
        if(why==5)atlas::sides::pending.refused=true;
        if(why==6)atlas::side_only_publisher=nullptr;
        if(why==7)atlas::side_consumer=nullptr;
        if(why==8)atlas::sides::pending.quads[atlas::sides::pending.count-1].context=2;
        check(!atlas::sides::finish_empty(display+(why==1?16:0),atlas::sides::scratch_base+(why==2?8192:0)));
        check(!atlas::sides::pending.count && !atlas::sides::armed());
        check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base));
        flush();check_no_gif();check(side_events.empty());
    }
    // EE and VU inspect only their own boundary. None of these pending PATH3
    // conditions may be overtaken; refusal does not consume the held bytes.
    for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<5;++why) {
        fresh_sides(mode);stage_sides(0,0,17);
        auto &h=ps2::gif::g_held;
        if(why==0)h.masked=true;
        if(why==1)h.mid_packet=true;
        if(why==2)h.left=1;
        if(why==3)h.flowing=true;
        if(why==4)h.data.assign(16,0x5a);
        const auto held=held_state();
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base)==(mode==2));
        flush();check_no_gif();check(side_events.empty() && held_state()==held);
    }
    fresh_sides(2);stage_sides(0,0,17);ps2::gif::g_scan[3].active=true;
    check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base));
    check(ps2::gs::queue::vu_messages.empty() && ps2::gif::g_scan[3].active);
    for(auto owner:{ps2::gs::queue::Role::Vu,ps2::gs::queue::Role::Render}) {
        fresh_sides(2);stage_sides(0,0,17);ps2::gs::queue::who=owner;
        check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base));
        check_no_gif();check(side_events.empty());
    }
    // The renderer retains its complete-stream and protected-capture gates.
    // A side-only record is never used to open a frame or terminate a capture.
    for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<12;++why) {
        fresh_sides(mode);stage_sides(0,0,17);
        if(why<3)ps2::gif::g_paths[why+1].active=true;
        if(why==3)ps2::gs::trace=true;
        if(why==4)ps2::gs::g_title_capture.id=1;
        if(why==5)ps2::gs::g_new_game_scratch.image=true;
        if(why==6)ps2::gs::g_new_game_band.id=1;
        if(why==7)ps2::gs::g_new_game_pair_capture=true;
        if(why==8)ps2::gs::g_new_game_capture.id=1;
        if(why==9)ps2::gs::g_fmv_capture.id=1;
        if(why==10)at1::model_transport::receiver.marker({{1,1,1,1,1,16},at1::model_transport::Kind::begin},0);
        if(why==11 && mode) {check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));atlas::side_consumer=nullptr;}
        else {if(why==11)atlas::side_consumer=nullptr;check(atlas::sides::finish_empty(display,atlas::sides::scratch_base)==(why!=11));}
        const auto state=state_bytes();const auto held=held_state();const auto paths=all_paths(ps2::gif::g_paths);
        flush();check_no_gif();check(side_events.empty());
        check(state_bytes()==state && held_state()==held && all_paths(ps2::gif::g_paths)==paths);
        if(why==10)check(at1::model_transport::receiver.active());
    }
    // Validate every record before the first batch; corrupt the second and
    // last batches to catch partial rendering, plus all framing failure modes.
    for(unsigned mode=0;mode<3;++mode)for(unsigned why=0;why<11;++why) {
        fresh_sides(mode);auto wire=empty_wire();
        auto header=atlas::word<atlas::side_only::Header>(wire.data());
        if(why==0)wire.clear();
        if(why==1)wire.resize(sizeof header-1);
        if(why==2)wire.pop_back();
        if(why==3)wire.push_back(0);
        if(why==4)header.count=0;
        if(why==5)header.count=UINT32_MAX;
        if(why==6)header.format^=1;
        if(why>=4 && why<=6)std::memcpy(wire.data(),&header,sizeof header);
        if(why>=7 && why<=9) {
            const auto at=sizeof header+(why==7?0:why==8?16:32)*sizeof(atlas::SideQuad);
            auto q=atlas::word<atlas::SideQuad>(wire.data()+at);
            if(why<9)q.offset=16;else q.context=2;
            std::memcpy(wire.data()+at,&q,sizeof q);
        }
        if(why==10)atlas::reset_epoch();
        submit_empty_wire(mode,wire);flush();check_no_gif();check(side_events.empty());
    }
    for(unsigned mode=1;mode<3;++mode)for(unsigned why=0;why<2;++why) {
        fresh_sides(mode);const auto wire=empty_wire();submit_empty_wire(mode,wire,why==0,why==1);
        flush();check_no_gif();check(side_events.empty());
    }
    fresh_sides(0);
    {
        const auto wire=empty_wire();std::vector<std::uint8_t> odd(wire.size()+1);
        std::memcpy(odd.data()+1,wire.data(),wire.size());
        ps2::gif::render_side_only_queued(odd.data()+1,unsigned(wire.size()));
        check_no_gif();check(side_events.size()==33 && side_batches==std::vector<std::size_t>{16,16,1});
    }
    // Reset invalidates the source list and queued metadata on either side of
    // VU forwarding. A new list behind the same real reset remains deliverable.
    for(unsigned mode=1;mode<3;++mode)for(bool forwarded:{false,true}) {
        fresh_sides(mode);stage_sides(0,0,17);check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));
        if(forwarded) {drain(true);ps2::gs::queue::who=ps2::gs::queue::Role::Emulation;}
        ps2::gif::reset();stage_sides(0,0,17,101);
        check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));flush();
        check_no_gif();check(side_events.size()==17);
        for(unsigned i=0;i<17;++i)check(side_events[i]==SideEvent{101+i,rgba(101+i),0,0});
    }
    // Both the encoder and each queue own allocation may refuse without any
    // original bytes to replay, duplicate callback or surviving pending list.
    for(unsigned mode=0;mode<3;++mode)for(long allocation=0;allocation<=(mode?1:0);++allocation) {
        fresh_sides(mode);stage_sides(0,0,17);allocation_failure::after=allocation;
        check(!atlas::sides::finish_empty(display,atlas::sides::scratch_base));
        check(allocation_failure::after==-1 && !atlas::sides::pending.count && !atlas::sides::armed());
        flush();check_no_gif();check(side_events.empty());
    }
    fresh_sides(2);stage_sides(0,0,17);check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));
    allocation_failure::after=0;drain(true);check(allocation_failure::after==-1);
    check(ps2::gs::queue::render_messages.empty());flush();check_no_gif();check(side_events.empty());
    // A render exception after an earlier batch is a render-owner failure,
    // never a silently swallowed transport allocation refusal.
    for(unsigned mode=0;mode<3;++mode) {
        fresh_sides(mode);stage_sides(0,0,33);atlas::side_consumer=throwing_consumer;throwing_batches=0;
        bool raised=false;
        try {check(atlas::sides::finish_empty(display,atlas::sides::scratch_base));flush();}
        catch(const std::bad_alloc &){raised=true;}
        check(raised && throwing_batches==2 && side_events.size()==16 && !atlas::sides::pending.count);
        check_no_gif();
    }

    // A culled quad adds no original bank bytes. One frontier may exceed both
    // the old 16-quad limit and the largest group measured in current scenes.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned count:{1u,16u,17u,33u,257u}) {
        fresh_sides(mode);write_side_stream(bank);stage_sides(bank,32,count);
        check(atlas::sides::pending.count==count && !atlas::sides::pending.refused);
        submit_sides(bank);
        const auto held_before=held_state();const auto scan_before=scan_state(ps2::gif::g_scan[3]);
        if(mode) {
            auto &q=side_outbox(mode);check(q.size()==1 && q.front().type==ps2::gs::queue::kGifAtlas);
            check(q.front().arg1==side_qwc && q.front().bytes.size()==sizeof side_stream+sizeof(atlas::WireHeader)+count*sizeof(atlas::SideQuad));
            check(!std::memcmp(q.front().bytes.data(),side_stream.data(),sizeof side_stream));
            // Both originals and metadata belong to the queue after sealing.
            ps2::scratch_revision::written(bank,sizeof side_stream);
            std::memset(ps2::g_spr+bank,0xff,sizeof side_stream);
            for(auto &side:atlas::sides::pending.quads){side.strip[0].x16=0;side.rgba=0;}
            if(mode==2) {
                const auto wire=q.front().bytes;
                // The queue's copy is larger than the typed side array. Do not
                // materialize a second typed copy merely to relay the same bytes.
                allocation_failure::watched_size=count*sizeof(atlas::SideQuad);
                allocation_failure::watched_calls=0;
                drain(true);
                allocation_failure::watched_size=0;
                check(allocation_failure::watched_calls==0);
                check(ps2::gs::queue::render_messages.size()==1 && ps2::gs::queue::render_messages.front().bytes==wire);
            }
        }
        // The render owner should reuse the validated GIF bytes and decode
        // only the bounded batch needed at each tag, not allocate every quad.
        if(mode) {
            allocation_failure::watched_size=count*sizeof(atlas::SideQuad);
            allocation_failure::watched_calls=0;
        }
        flush();
        if(mode) {
            allocation_failure::watched_size=0;
            check(allocation_failure::watched_calls==0);
        }
        check_original();check(side_events.size()==count);
        check(side_batches.size()==(count+atlas::side_batch_size-1)/atlas::side_batch_size);
        for(unsigned i=0;i<count;++i)check(side_events[i]==SideEvent{i+1,rgba(i+1),32,1});
        const auto held_after=held_state();const auto scan_after=scan_state(ps2::gif::g_scan[3]);
        fresh_sides(mode);ps2::gif::transfer(3,reinterpret_cast<const std::uint8_t*>(side_stream.data()),side_qwc);
        check(held_state()==held_before && scan_state(ps2::gif::g_scan[3])==scan_before);
        flush();check_original();check(held_state()==held_after && scan_state(ps2::gif::g_scan[3])==scan_after);
    }
    // Exhaust each frontier before its next original tag; the terminal group
    // belongs after the last original write, including across chunk boundaries.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}) {
        fresh_sides(mode);write_side_stream(bank);
        stage_sides(bank,0,17);stage_sides(bank,32,33,18);stage_sides(bank,64,17,51);
        submit_sides(bank);flush();check_original();check(side_events.size()==67);
        check(side_batches==std::vector<std::size_t>{16,1,16,16,1,16,1});
        for(unsigned i=0;i<67;++i) {
            const unsigned position=i<17?0:i<50?1:2;
            check(side_events[i]==SideEvent{i+1,rgba(i+1),position*32,position});
        }
    }
    // An identical-byte write revokes only the side records whose original
    // frontier used that lane. Both other authorities survive in order.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned stale:{32u,64u}) {
        fresh_sides(mode);write_side_stream(bank);
        stage_sides(bank,0,1,101);stage_sides(bank,32,2,201);stage_sides(bank,64,1,301);
        ps2::scratch_revision::written(bank+stale-8,8);
        submit_sides(bank);flush();check_original();
        std::vector<SideEvent> expected{{101,rgba(101),0,0}};
        if(stale==64) {
            expected.emplace_back(201,rgba(201),32,1);
            expected.emplace_back(202,rgba(202),32,1);
        } else expected.emplace_back(301,rgba(301),64,2);
        check(side_events==expected);
    }
    // Framing, whole-tag offsets and epoch refusals retire all metadata while
    // the complete original prefix goes through its ordinary owner exactly once.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bad=0;bad<10;++bad) {
        fresh_sides(mode);auto m=side_message();atlas::WireBuffer wire;
        check(!atlas::encode(m,wire).empty());
        const auto header_at=sizeof side_stream, sides_at=header_at+sizeof(atlas::WireHeader);
        auto header=atlas::word<atlas::WireHeader>(wire.data()+header_at);
        if(bad==0)atlas::reset_epoch();
        if(bad==1)wire.resize(header_at+sizeof header-1);
        if(bad==2)wire.pop_back();
        if(bad==3)wire.push_back(0);
        if(bad==4){header.side_count=UINT32_MAX;std::memcpy(wire.data()+header_at,&header,sizeof header);}
        if(bad==5){header.count=1;std::memcpy(wire.data()+header_at,&header,sizeof header);}
        if(bad==6){header.side_count=0;std::memcpy(wire.data()+header_at,&header,sizeof header);}
        if(bad>=7) {
            const auto at=sides_at+(bad==8?16*sizeof(atlas::SideQuad):0);
            auto q=atlas::word<atlas::SideQuad>(wire.data()+at);
            if(bad==7)q.offset=16; // Inside a PACKED payload, not at its tag.
            if(bad==8)q.offset=0; // Earlier offset after an already valid group.
            if(bad==9)q.context=2;
            std::memcpy(wire.data()+at,&q,sizeof q);
        }
        check(atlas::original_bytes(side_qwc,wire).size()==sizeof side_stream);
        if(mode==2) ps2::gs::queue::post(ps2::gs::queue::kGifAtlas,3,side_qwc,wire.data(),wire.size());
        else ps2::gif::transfer_atlas_queued(wire.data(),side_qwc,wire.size());
        flush();
        check_original();check(side_events.empty());
        // Exercise the render decoder independently; its fallback is not a post.
        fresh_sides(0);
        if(bad!=0 && wire.size()>=header_at+sizeof header) {
            header=atlas::word<atlas::WireHeader>(wire.data()+header_at);
            header.epoch=atlas::epoch.load();
            std::memcpy(wire.data()+header_at,&header,sizeof header);
        }
        ps2::gif::render_atlas_queued(wire.data(),side_qwc,wire.size());
        check_original();check(side_events.empty());
    }
    for(unsigned mode=1;mode<3;++mode) {
        fresh_sides(mode);write_side_stream(0);stage_sides(0,32,33);submit_sides(0);
        atlas::reset_epoch();flush();check_original();check(side_events.empty());
    }
    // A queue is byte storage, not an aligned array of C++ objects.
    fresh_sides(0);
    {
        auto m=side_message();
        atlas::WireBuffer storage;
        const auto wire=atlas::encode(m,storage);
        check(!wire.empty());
        std::vector<std::uint8_t> odd(wire.size()+1);
        std::memcpy(odd.data()+1,wire.data(),wire.size());
        ps2::gif::render_atlas_queued(odd.data()+1,m.qwc,unsigned(wire.size()));
        check_original();check(side_batches==std::vector<std::size_t>{16,1});
        for(unsigned i=0;i<17;++i)check(side_events.at(i)==SideEvent{i+1,rgba(i+1),32,1});
    }
    // No complete original prefix means there is nothing bounded to replay.
    for(unsigned qwc:{0u,side_qwc,513u}) {
        fresh_sides(0);const auto *data=reinterpret_cast<const std::uint8_t*>(side_stream.data());
        ps2::gif::transfer_atlas_queued(data,qwc,sizeof side_stream-1);
        ps2::gif::render_atlas_queued(data,qwc,sizeof side_stream-1);
        check(ps2::gs::writes.empty() && side_events.empty());
    }
    // The dynamic list keeps the original ownership checks and bank lifetime.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bad=0;bad<5;++bad) {
        fresh_sides(mode);write_side_stream(0);stage_sides(0,bad==0?16:32,33);
        if(bad==1)ps2::scratch_revision::written(24,8); // Same-byte ABA revokes the frontier.
        if(bad==2)ps2::dma_fixture::g_ch[2].chcr=5;
        if(bad==3)atlas::reset_epoch();
        if(bad==4)ps2::gif::g_held.masked=true;
        submit_sides(0);drain(true);
        if(bad==4) {
            ps2::gs::queue::who=mode==2?ps2::gs::queue::Role::Vu:ps2::gs::queue::Role::Emulation;
            check(ps2::gif::g_held.data.size()==sizeof side_stream);
            ps2::gif::g_held.masked=false;ps2::gif::release(false);
        }
        flush();check_original();check(side_events.empty());
        atlas::sides::discard(); // The existing authenticated flush/reset join.
        ps2::dma_fixture::g_ch[2].chcr=1;
        stage_sides(0,32,17);submit_sides(0);flush();
        check(side_events.size()==17 && ps2::gs::writes.size()==4);
    }
    // Allocation refusal at either staging growth cannot expose the first
    // half of a claim. The existing flush/reset boundary permits the next bank.
    for(long allocation:{0l,1l}) {
        fresh_sides(0);atlas::sides::pending={};write_side_stream(0);
        allocation_failure::after=allocation;stage_sides(0,32,1);
        check(allocation_failure::after==-1 && !atlas::sides::pending.count && atlas::sides::pending.refused);
        stage_sides(0,32,1);check(!atlas::sides::pending.count);
        submit_sides(0);check_original();check(side_events.empty());
        atlas::sides::discard();stage_sides(0,32,17);submit_sides(0);
        check(side_events.size()==17 && ps2::gs::writes.size()==4);
    }
    // Failed seal and encode allocations preserve the original tape.
    for(unsigned mode=0;mode<3;++mode) {
        fresh_sides(mode);write_side_stream(0);stage_sides(0,32,33);
        allocation_failure::after=0;submit_sides(0);check(allocation_failure::after==-1);
        flush();check_original();check(side_events.empty() && !atlas::sides::armed());
    }
    for(unsigned mode=1;mode<3;++mode) {
        fresh_sides(mode);auto m=side_message();
        allocation_failure::after=0;ps2::gif::transfer_atlas(m);
        flush();check(allocation_failure::after==-1);check_original();check(side_events.empty());
    }
    // Normal RAM atlas claims share the wire format and remain value-owned.
    fresh_sides(0);atlas::Message ram{};ram.epoch=atlas::epoch.load();ram.qwc=atlas::quad_words;ram.count=1;
    ram.claims[0]={0,{0,0,1,1}};
    ps2::store<std::uint64_t>(ram.stream.data(),0xa0ba400000008001ull);
    ps2::store<std::uint64_t>(ram.stream.data()+8,0xffffff4343434361ull);
    ps2::store<std::uint64_t>(ram.stream.data()+32,(0x13ull<<20)|(1ull<<26)|(1ull<<30));
    for(unsigned i=0;i<4;++i) {
        ps2::store<std::uint32_t>(ram.stream.data()+(3+2*i)*16,(i&1)?32:0);
        ps2::store<std::uint32_t>(ram.stream.data()+(3+2*i)*16+4,(i&2)?32:0);
    }
    check(atlas::valid(ram));atlas::WireBuffer wire;check(!atlas::encode(ram,wire).empty());
    auto decoded=side_message();check(atlas::decode(ram.qwc,wire,decoded));
    check(decoded.count==1 && !decoded.side_count && decoded.sides.empty() && decoded.claims[0].cell.right==1);
    check(!std::memcmp(decoded.stream.data(),ram.stream.data(),ram.qwc*16));
    // Asset-free mixed envelope regression, independent of retail AOT.
    // The ordinary PACKED tag and side records share a single DMA, including
    // an identical-byte overwrite that revokes only the cell receipt.
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})for(unsigned variant=0;variant<3;++variant) {
        fresh_sides(mode);
        ps2::scratch_revision::written(bank,atlas::quad_bytes);
        std::memcpy(ps2::g_spr+bank,ram.stream.data(),atlas::quad_bytes);
        atlas::scratch_cells::stage(display,bank,std::span<const std::uint8_t,atlas::quad_bytes>(ps2::g_spr+bank,atlas::quad_bytes),ram.claims[0].cell);
        check(atlas::scratch_cells::has_pending());
        stage_sides(bank,0,1);
        atlas::sides::arm(display,atlas::sides::scratch_base+bank,atlas::quad_words);
        atlas::scratch_cells::arm(display,atlas::sides::scratch_base+bank,atlas::quad_words);
        if(variant==1)ps2::scratch_revision::written(bank+160,16);
        ps2::dma_fixture::deliver(2,atlas::sides::dma_base+bank,atlas::quad_words);
        if(mode) {
            auto &messages=side_outbox(mode);check(messages.size()==1 && messages.front().type==ps2::gs::queue::kGifAtlas);
            const auto view=atlas::view_wire(atlas::quad_words,messages.front().bytes);
            check(view.valid() && view.header.count==unsigned(variant!=1) && view.header.side_count==1);
            if(variant==2)atlas::side_consumer=nullptr;
            std::memset(ps2::g_spr+bank,0xff,atlas::quad_bytes);
        }
        flush();check(!atlas::scratch_cells::has_pending());
        check(side_events.size()==unsigned(!mode || variant!=2));
        check(ps2::gif::g_tags[3][0]==1 && !ps2::gif::g_paths[3].active);
    }
    std::cout<<"PASS dense Qmap side lists, owned queues, ordered chunks and fallback: "<<cases<<" cases, "<<checks<<" checks\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
