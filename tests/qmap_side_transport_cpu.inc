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
unsigned rgba(unsigned id) { return 0x40804020u^id; }
void consume_sides(const ps2::gs::State &,std::span<const atlas::SideQuad> quads) {
    check(!quads.empty() && quads.size()<=atlas::side_batch_size);
    side_batches.push_back(quads.size());
    for(const auto &q:quads) {
        const auto id=q.strip[0].x16;
        check(q.rgba==rgba(id) && q.tex0==0x1020u+id && q.context==(id&1u));
        side_events.emplace_back(id,q.rgba,q.offset,ps2::gs::writes.size());
    }
}
void fresh_sides(unsigned mode) {
    fresh(mode);atlas::reset_epoch();atlas::clear();atlas::sides::discard();
    atlas::side_consumer=consume_sides;side_events.clear();side_batches.clear();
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
}

int main(){try{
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
    std::cout<<"PASS dense Qmap side lists, owned queues, ordered chunks and fallback: "<<cases<<" cases, "<<checks<<" checks\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
