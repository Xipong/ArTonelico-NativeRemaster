#include "at1_hse_pose_cut.hpp"
#include "at1_hse_pose_transfer.hpp"
#include <cstdlib>
// Reuse the pinned checked loader/material/trig fixture, not its main.
#define main unused_ingress_main
#include "hse_pose_ingress_cpu.cpp"
#undef main

namespace cut_fixture {
using namespace ps2;
using gen::set32;
using gen::fpu_compare;
using gen::unit_00B2;
using gen::kMaxDepth;
constexpr unsigned gp=0x110000, vram_pages=0xc20000+24864, bank_a=sink+0x10000, bank_b=sink;
constexpr unsigned dma_slot=0x1234, kit=0x13000;
unsigned resumes_to_force=0;
bool preempt(Cpu &) { return std::exchange(resumes_to_force,0u)!=0; }
std::vector<unsigned> writer_offsets;
std::vector<std::uint8_t> sent;
std::vector<unsigned> services;
using FrozenSend = void (*)(void *, std::uint32_t, std::span<const std::uint8_t>);
FrozenSend frozen_send{};
void *frozen_context{};
void unit_0003(Cpu &,unsigned,unsigned);
void unit_0001(Cpu &,unsigned,unsigned);
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    services.push_back(entry);
    if (entry==253) assert(c.r[4].d[0]==dma_slot && !c.r[5].d[0] && !c.r[6].d[0]);
    else if (entry==132) assert(!c.r[4].d[0] && !c.r[5].d[0]);
    else {
        assert(entry==239 && c.r[4].d[0]==dma_slot);
        const auto at=c.r[5].w[0], n=c.r[6].w[0];
        assert((at==bank_a || at==bank_b) && n<512);
        sent.insert(sent.end(),g_ram+at,g_ram+at+16*n);
        if (frozen_send) frozen_send(frozen_context,at,{g_ram+at,16*n});
    }
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {
    assert(entry==123);
    services.push_back(entry);
    c.pc=c.r[31].w[0];
}
#include "hse_pose_cut_retail_units.hpp"
void unit_0003(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==175 || entry==173) mark(c,entry,depth);
    else gen::unit_0003(c,entry,depth);
}
}

namespace {
namespace cut = ps2::at1_hse_pose_cut;
using cut_fixture::kit;
constexpr cut::Owner owner{5,27,false};
constexpr cut::Stamp attachment{9,4};
constexpr std::uint32_t caller=0x1253bc;
constexpr unsigned image_first=2662;

auto isolated_trig(void *,float angle) noexcept -> std::optional<geom::SinCos> {
    // The producer oracle can use original AOT trig with a disjoint stack;
    // the Feed itself has no observable guest RAM side effect.
    constexpr auto base=stack-0x10000-4096;
    std::array<std::uint8_t,4096> before;
    std::memcpy(before.data(),g_ram+base,before.size());
    const auto value=trig(nullptr,angle);
    std::memcpy(g_ram+base,before.data(),before.size());
    return value;
}

struct Consumer {
    enum class Mode { no_reader, refuse, accept };
    Mode mode;
    unsigned probes{}, tries{}, receipts{};
    std::uint64_t order{42};
    cut::Completed proof{};
    std::optional<cut::Group> native;

    static std::optional<cut::Source> read(void *p,const Cpu &c) noexcept {
        auto &s=*static_cast<Consumer *>(p);
        ++s.probes;
        assert(c.r[4].d[0]==kit);
        if (s.mode==Mode::no_reader) return {};
        auto config=scene;
        config.draw_order=s.order;
        return cut::Source{attachment,config};
    }
    static bool commit(void *p,const cut::Key &slot,cut::Group &&group) noexcept {
        auto &s=*static_cast<Consumer *>(p);
        ++s.tries;
        assert(slot.target==attachment && slot.order==s.order && slot.opacity.zero==0);
        assert(cut_fixture::writer_offsets.empty()); // native acceptance precedes the first legacy writer
        if (s.mode!=Mode::accept) return false;
        assert(!s.native && group.passes.size()==13 && group.images.size()==2);
        s.native.emplace(std::move(group));
        return true;
    }
    static void complete(void *p,const cut::Key &slot,cut::Completed proof) noexcept {
        auto &s=*static_cast<Consumer *>(p);
        assert(slot.target==attachment && slot.order==s.order && s.native && !s.receipts);
        ++s.receipts;
        s.proof=proof;
        assert(cut_fixture::writer_offsets.size()==proof.axis+proof.rotated);
    }
};

struct Replay {
    Cpu cpu;
    Consumer consumer;
    std::vector<std::uint8_t> final_ram, dma;
    std::vector<unsigned> addresses, services, alpha;
};

Replay run(const std::vector<std::uint8_t> &reset,Consumer::Mode mode,bool rotated,bool with_yield,
           bool child_handoff=false,bool tamper_after_commit=false) {
    using namespace cut_fixture;
    std::ranges::copy(reset,g_ram);
    writer_offsets.clear(); sent.clear(); services.clear(); gen::alpha_writes.clear(); gen::clut_writes=0;
    st16(kit+12,320); st16(kit+14,224); st32(kit+16,1400);
    st16(kit+124,0); st16(kit+126,0); st16(kit+128,7);
    st8(kit+131,rotated?3:1); st16(kit+132,rotated?137:0);
    // The original residency branch runs against a configured in-memory
    // surface and updates per-page reference stamps without external IO.
    st32(gp-17172,20);
    for (unsigned i=0;i<5;++i) {
        const auto tex=tex_table+320*(image_first+i);
        st32(tex,32*(100+2*i)); st16(tex+26,64); // initial page + 2 resident pages
    }
    st32(0xae0000-6544+816,dma_slot);
    st32(gp-32408,bank_a); st32(gp-32404,bank_b);
    st32(gp-32400,bank_a); st32(gp-32396,bank_b);
    const auto preexisting=rotated?0u:489u;
    if (preexisting) std::memset(g_ram+bank_a,0x5a,16*preexisting);
    const auto bank=rotated?bank_b:bank_a;
    st32(writer,bank+16*preexisting); st32(writer+4,bank);
    st32(writer+48,preexisting); st32(writer+64,rotated?1:0); st32(writer+100,0);
    auto c=cpu(kit,caller);
    set32(c.r[28],gp);
    resumes_to_force=with_yield?1:0;

    Consumer consumer{mode};
    cut::Session session({&consumer,Consumer::read,Consumer::commit,Consumer::complete,&assets::session(),{nullptr,isolated_trig}});
    {
        cut::Dispatch scope(session,c,owner);
        draw(c,146,child_handoff?kMaxDepth:0);
    }
    if (child_handoff) {
        assert(c.pc==0x10e194 && c.r[31].d[0]==0x126410u);
        {
            cut::Dispatch scope(session,c,owner);
            gen::texclut(c,209,0);
            assert(c.pc==0x126410);
        }
        {
            cut::Dispatch scope(session,c,owner);
            draw(c,147,0);
        }
    }
    if (with_yield) {
        assert(c.pc==(0x1264d8u|kUnwind) && writer_offsets.size()==1);
        assert(session.pending()==(mode==Consumer::Mode::accept));
        const auto state=c;
        c.pc=0x100000;
        for (const auto other:{cut::Owner{5,28,false},cut::Owner{5,27,true}}) {
            cut::Dispatch scope(session,c,other);
            assert(cut::regs(c,0xffffffffff434316ull,false)==0xffffffffff434316ull);
        }
        assert(session.pending()==(mode==Consumer::Mode::accept));
        c=state;
        c.pc&=~kUnwind;
        c.budget=1000000;
        if (tamper_after_commit) st16(kit+132,137); // different writer than the committed plan
        {
            cut::Dispatch scope(session,c,owner);
            draw(c,149,0);
        }
    }
    assert(c.pc==caller && c.r[29].d[0]==stack && !session.pending());
    assert(writer_offsets.size()==13 && ld32(gp-17172)==46); // 13 parts * 2 pages
    assert(ld16(vram_pages+2*100)>=20 && ld16(vram_pages+2*103)>=20);
    assert(consumer.probes==1 && consumer.tries==(mode==Consumer::Mode::no_reader?0u:1u));
    const bool accepted=mode==Consumer::Mode::accept;
    assert(consumer.receipts==unsigned(accepted));
    if (accepted) {
        assert(consumer.proof.resumes==unsigned(with_yield)+2*unsigned(child_handoff));
        assert(consumer.proof.axis==(rotated?0u:13u) && consumer.proof.rotated==(rotated?13u:0u));
    }
    assert(gen::alpha_writes==(rotated?std::vector<unsigned>{0x48,0x44}:std::vector<unsigned>{}));
    assert(services==(rotated?std::vector<unsigned>{}:std::vector<unsigned>{253,132,123,239}));
    return {c,std::move(consumer),{g_ram,g_ram+kRamSize},sent,writer_offsets,services,gen::alpha_writes};
}

void compare(const Replay &legacy, Replay &candidate, bool accepted,bool rotated) {
    using namespace cut_fixture;
    assert(std::memcmp(&legacy.cpu,&candidate.cpu,sizeof(Cpu))==0);
    assert(legacy.addresses==candidate.addresses && legacy.services==candidate.services && legacy.alpha==candidate.alpha);
    assert(legacy.dma.size()==candidate.dma.size());
    const std::uint64_t tags=rotated?0xffffff4343434316ull:0xffffffffff434316ull;
    const std::uint64_t no_raster=rotated?0xffffffc3c3c3c316ull:0xffffffffffc3c316ull;
    unsigned dma_deltas=0;
    for (const auto ptr:legacy.addresses) {
        const auto at=ptr+8;
        std::uint64_t old{}, now{};
        std::memcpy(&old,legacy.final_ram.data()+at,8);
        std::memcpy(&now,candidate.final_ram.data()+at,8);
        assert(old==tags && now==(accepted?no_raster:tags));
        std::memcpy(candidate.final_ram.data()+at,&old,8);
        if (at>=bank_a && at+8<=bank_a+legacy.dma.size()) {
            const auto offset=at-bank_a;
            std::uint64_t original{}, modified{};
            std::memcpy(&original,legacy.dma.data()+offset,8);
            std::memcpy(&modified,candidate.dma.data()+offset,8);
            assert(original==tags && modified==(accepted?no_raster:tags));
            ++dma_deltas;
            std::memcpy(candidate.dma.data()+offset,&original,8);
        }
    }
    assert(dma_deltas==(rotated?0u:2u));
    assert(legacy.dma==candidate.dma && legacy.final_ram==candidate.final_ram);
}

namespace transfer=ps2::at1_hse_pose_transfer;
enum class Fault { none, rotated, submit_refused, render_refused, stale_color, stale_depth, stale_writes,
    stale_layout, wrong_order, wrong_owner, same_bytes_rewrite, foreign_dispatch, split };

struct Ordered {
    static constexpr transfer::Target target{attachment,177,178,831};
    static constexpr unsigned earlier=2;
    Fault fault;
    unsigned flushes{};
    transfer::scene::WorkPool<1> work;
    transfer::Feed feed;
    std::vector<std::uint8_t> rendered, originals;
    std::vector<unsigned> actions;
    unsigned parts{}, native{};
    explicit Ordered(Fault fault):fault(fault),feed(this,read,assets::session(),{nullptr,isolated_trig}) {
        feed.target(target);
    }
    static auto read(void *,const Cpu &) noexcept -> std::optional<cut::Source> {
        auto config=scene;
        config.draw_order=37;
        return cut::Source{target.stamp,config};
    }
    static void flush(void *context,std::uint32_t at,std::span<const std::uint8_t> bytes) {
        auto &f=*static_cast<Ordered *>(context);
        f.originals.insert(f.originals.end(),bytes.begin(),bytes.end());
        ++f.flushes;
        const auto source=transfer::FlushSite::take(at,bytes.size(),true);
        assert(source.sequence && source.bank==at);
        assert(!transfer::FlushSite::take(at,bytes.size(),true).sequence); // one-shot witness
        transfer::Marker queued{};
        std::array<std::uint8_t,transfer::Feed::max_bytes> queued_original,queued_state;
        const auto accepted=f.feed.handoff(source,bytes,f.work,[&](transfer::Marker marker,auto original,auto state) noexcept {
            if (f.fault==Fault::submit_refused) return false;
            queued=marker;
            std::ranges::copy(original,queued_original.begin());
            std::ranges::copy(state,queued_state.begin());
            return true;
        });
        if (accepted) {
            const auto marker=queued;
            const auto prefix=marker.position.prefix;
            assert(prefix>=16*earlier && marker.position.extent==bytes.size());
            assert(prefix==cut_fixture::writer_offsets.front()-at);
            assert(marker.position.bank==at && marker.position.invocation==37 && marker.position.transfer==source.sequence);
            auto current=transfer::Position{target,owner,37,source.sequence,at,cut_fixture::writer_offsets.front()-at,
                                            static_cast<std::uint32_t>(bytes.size())};
            if (f.fault==Fault::stale_color) ++current.target.color;
            if (f.fault==Fault::stale_depth) ++current.target.depth;
            if (f.fault==Fault::stale_writes) ++current.target.writes;
            if (f.fault==Fault::stale_layout) ++current.target.stamp.layout;
            if (f.fault==Fault::wrong_order) ++current.transfer;
            (void)transfer::receive(f.work,marker,std::span(queued_original).first(bytes.size()),
                std::span(queued_state).first(bytes.size()),[&](auto prefix) {
                f.actions.push_back(0);
                f.rendered.insert(f.rendered.end(),prefix.begin(),prefix.end());
            },[&] {
                assert(f.rendered.size()==current.prefix);
                return current;
            },[&](const auto &attachment,const auto &group) {
                assert(f.actions==std::vector<unsigned>{0} && attachment==target);
                assert(group.images.size()==2 && group.passes.size()==13);
                const auto &first=std::get<at1::effect_author::ImageQuad>(group.passes.front());
                assert(first.scissor && first.scissor->left==scene.scissor->left);
                assert(first.material.blend==(f.fault==Fault::rotated ? mat::Material::Blend::additive : mat::Material::Blend::source_over));
                f.actions.push_back(1);
                if (f.fault==Fault::render_refused) return false;
                ++f.native;
                f.parts+=group.passes.size();
                return true;
            },[&](auto tail) {
                f.actions.push_back(2);
                f.rendered.insert(f.rendered.end(),tail.begin(),tail.end());
            });
        } else f.rendered.insert(f.rendered.end(),bytes.begin(),bytes.end());
    }
};

void ordered_replay(const std::vector<std::uint8_t> &reset,Fault fault) {
    using namespace cut_fixture;
    std::ranges::copy(reset,g_ram);
    writer_offsets.clear(); sent.clear(); services.clear(); gen::alpha_writes.clear(); gen::clut_writes=0;
    const auto rotated=fault==Fault::rotated;
    st16(kit+12,320); st16(kit+14,224); st32(kit+16,1400);
    st16(kit+124,0); st16(kit+126,0); st16(kit+128,7);
    st8(kit+131,rotated?3:1); st16(kit+132,rotated?137:0);
    st32(gp-17172,20);
    for (unsigned i=0;i<5;++i) {
        const auto tex=tex_table+320*(image_first+i);
        st32(tex,32*(100+2*i)); st16(tex+26,64);
    }
    st32(0xae0000-6544+816,dma_slot);
    st32(gp-32408,bank_a); st32(gp-32404,bank_b);
    st32(gp-32400,bank_a); st32(gp-32396,bank_b);
    const auto earlier=fault==Fault::split ? 489u : Ordered::earlier;
    const auto bank=rotated ? bank_b : bank_a;
    // Two empty EOP tags model earlier complete Path3 work without giving
    // the ordered HSE consumer a tag parser.
    if (fault==Fault::split) std::memset(g_ram+bank,0x5a,16*earlier);
    else for (unsigned i=0;i<earlier;++i) {
        st64(bank+16*i,0x8000u);
        st64(bank+16*i+8,0);
    }
    st32(writer,bank+16*earlier); st32(writer+4,bank);
    st32(writer+48,earlier); st32(writer+64,rotated ? 1 : 0); st32(writer+100,0);
    auto c=cpu(kit,caller);
    set32(c.r[28],gp);
    Ordered observer(fault);
    frozen_context=&observer;
    frozen_send=Ordered::flush;
    resumes_to_force=1;
    {
        cut::Dispatch scope(observer.feed.session(),c,owner);
        draw(c,146,rotated ? kMaxDepth : 0);
    }
    if (rotated) {
        assert(c.pc==0x10e194 && c.r[31].d[0]==0x126410u);
        { cut::Dispatch scope(observer.feed.session(),c,owner); gen::texclut(c,209,0); }
        assert(c.pc==0x126410);
        { cut::Dispatch scope(observer.feed.session(),c,owner); draw(c,147,0); }
    }
    assert(c.pc==(0x1264d8u|kUnwind) && writer_offsets.size()==1);
    if (fault==Fault::same_bytes_rewrite) {
        const auto at=writer_offsets[0]+8;
        observer.feed.wrote(at,8);
        st64(at,ld64(at));
    }
    if (fault==Fault::foreign_dispatch) {
        cut::Dispatch foreign(observer.feed.session(),c,cut::Owner{5,28,false});
        assert(!observer.feed.session().pending());
    }
    c.pc&=~kUnwind;
    c.budget=1000000;
    { cut::Dispatch scope(observer.feed.session(),c,owner); draw(c,149,0); }
    assert(!observer.feed.session().pending() && c.pc==caller && c.r[29].d[0]==stack);
    assert(writer_offsets.size()==13 && ld32(gp-17172)==46);
    assert(gen::alpha_writes==(rotated?std::vector<unsigned>{0x48,0x44}:std::vector<unsigned>{}));
    set32(c.r[4],writer);
    // Execute the real ordinary flush; only its DMA syscall is a test seam.
    {
        const auto flushing_owner=fault==Fault::wrong_owner ? cut::Owner{5,28,false} : owner;
        cut::Dispatch scope(observer.feed.session(),c,flushing_owner);
        cut_fixture::unit_0001(c,259,0);
    }
    frozen_send=nullptr;
    const bool accepted=fault==Fault::none || fault==Fault::rotated;
    assert(observer.native==unsigned(accepted) && observer.parts==(accepted?13u:0u));
    assert(observer.rendered.size()==observer.originals.size() && observer.originals==sent);
    assert(observer.flushes==(fault==Fault::split?2u:1u));
    if (accepted) {
        assert((observer.actions==std::vector<unsigned>{0,1,2}));
        const std::uint64_t tags=rotated?0xffffff4343434316ull:0xffffffffff434316ull;
        const std::uint64_t state=rotated?0xffffffc3c3c3c316ull:0xffffffffffc3c316ull;
        for (auto at:writer_offsets) {
            assert(ld64(at+8)==tags);
            const auto offset=at-bank+8;
            assert(load<std::uint64_t>(observer.rendered.data()+offset)==state);
            store(observer.rendered.data()+offset,tags);
        }
    }
    assert(observer.rendered==observer.originals); // every other byte, on every leg
}
}

int main(int argc,char **argv) {
    assert(argc==3 || argc==4);
    asset_dir=argv[2];
    const auto elf=file(argv[1]);
    assert(elf.size()>=0x1000+9938616);
    std::copy_n(elf.begin()+0x1000,9938616,g_ram+0x100000);
    for (unsigned i=0;i<32;++i) st16(registry+20*i,0xffff);
    load_actor(kit,0);
    const std::vector<std::uint8_t> reset(g_ram,g_ram+kRamSize);
    if (argc==4) {
        assert(std::string_view(argv[3])=="--committed-writer-drift");
        std::set_terminate([] { std::_Exit(73); });
        run(reset,Consumer::Mode::accept,false,true,false,true);
        return 74;
    }
    const auto legacy=run(reset,Consumer::Mode::no_reader,false,true);
    auto refused=run(reset,Consumer::Mode::refuse,false,true);
    compare(legacy,refused,false,false);
    auto axis=run(reset,Consumer::Mode::accept,false,true);
    compare(legacy,axis,true,false);
    const auto legacy_turn=run(reset,Consumer::Mode::no_reader,true,false,true);
    auto turn=run(reset,Consumer::Mode::accept,true,false,true);
    compare(legacy_turn,turn,true,true);
    for (const auto fault:{Fault::none,Fault::rotated,Fault::submit_refused,Fault::render_refused,
                           Fault::stale_color,Fault::stale_depth,Fault::stale_writes,Fault::stale_layout,
                           Fault::wrong_order,Fault::wrong_owner,Fault::same_bytes_rewrite,Fault::foreign_dispatch,Fault::split})
        ordered_replay(reset,fault);
    std::cout << "cutover: 26 ordered native parts, 1 loop resume + 2 child handoffs, original DMA/page refs/state; refused leg identical\n";
    std::cout << "ordered handoff: 26 retail parts in the ordinary flush, full legacy bytes on 11 refused legs\n";
    return 0;
}
