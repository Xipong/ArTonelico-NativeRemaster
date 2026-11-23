// Real retail author, SPSC rings, PATH3 hold and GIF/GS consumer. The
// production WGPU draw seam (including refusal) is linked, not simulated.
#include "gs/gs.cpp"
#include "gs/gpu/gpu.cpp"
#include <string_view>

namespace ps2::vif { void flush(int) {} }
namespace {
namespace q=ps2::gs::queue;
namespace cut=ps2::gs::battle_particle_ordered;
namespace gpu=ps2::gs::gpu;
constexpr unsigned dma=0x80000000, qwc=26, x=1728*16, y=1824*16;
constexpr std::uint64_t prefix_value=0xc00000048ull, suffix_value=0x123456;
std::vector<std::uint8_t> original;
void check(bool b,const char *m) { if (!b) throw std::runtime_error(m); }
void put_ad(unsigned at,unsigned reg,std::uint64_t value) {
    const auto a=packet+16*at;
    st64(a,0x1000000000008001ULL); st64(a+8,0xe); st64(a+16,value); st64(a+24,reg);
}
void author() {
    std::fill_n(g_spr,qwc*16,0); // A+D and the retail writer leave unused lanes alone
    put_ad(0,0x42,prefix_value); // same physical GS context, before native scheduling
    st32(context,packet+32); st32(context+48,2);
    for (unsigned i=0;i<2;++i) {
        const auto setf=[](unsigned at,float f) { st32(actor+at,std::bit_cast<unsigned>(f)); };
        const float w=1.f+i;
        setf(0x10,.512f); setf(0x70,173.91f+w); setf(0x74,115.71f-w);
        setf(0xb0,2083.511f+w); setf(0xb4,2031.927f-w); setf(0xb8,2293.51f); setf(0xbc,w);
        st32(actor+0x40,70); st32(actor+0x44,20); st32(actor+0x48,150); st32(actor+0x4c,87);
        Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
        set32(c.r[4],context); set32(c.r[5],actor); set32(c.r[16],actor); set32(c.r[17],context);
        set32(c.r[29],stack); set32(c.r[31],0x12f950);
        unit_0018(c,0);
        check(c.pc==0x12f950 && ld32(context)==packet+32+(i+1)*176,"retail particle return");
    }
    put_ad(24,0x3d,suffix_value);
    if (original.empty()) original.assign(g_spr,g_spr+qwc*16);
    check(std::ranges::equal(original,std::span(g_spr,qwc*16)),"original AOT payload drift");
}
void legacy_packet(const std::uint8_t *data,unsigned n) { gif::transfer(3,data,n); }
void submit_author(bool bypass=false) {
    q::role()=q::Role::Emulation;
    author();
    const std::span<const std::uint8_t> bytes(g_spr,qwc*16);
    const auto admitted=!bypass && ingress::deliver_ordered(dma,bytes,legacy_packet);
    check(admitted==!bypass,"unexpected EE ingress result");
    if (!admitted) legacy_packet(bytes.data(),qwc);
    ingress::retire_transfer(dma,bytes.size());
    std::fill_n(g_spr,bytes.size(),0xcd); // queue must own immutable original
    q::outbox().flush();
}
unsigned drain(bool unknown=false,std::span<const std::uint8_t> exact={}) {
    q::role()=q::Role::Render;
    q::Header h;
    const std::uint8_t *data;
    unsigned carriers=0, seen=0;
    while(q::render().peek(h,data)) {
        check(h.type==q::kGif,"EE sent a separate command/receipt instead of one GIF item");
        if (!exact.empty()) {
            check(h.arg0==3 && seen+16*h.arg1<=exact.size() &&
                  !std::memcmp(data,exact.data()+seen,16*h.arg1),"queued original bytes changed or moved");
            seen+=16*h.arg1;
        }
        if (const auto m=cut::trailer(h.arg0,data,h.arg1,h.bytes)) {
            ++carriers;
            if (h.arg1) check(h.arg1==22 && (exact.empty() ? std::memcmp(data,original.data()+32,22*16)==0
                                                           : seen==24*16),"carrier changed the original owned GIF range");
            auto mark=*m;
            if (unknown) { cut::retire(mark); mark.ticket.serial=0; }
            gs::render_battle_particle_gif(mark,data,h.arg1,true);
        } else {
            gif::render_queued(h.arg0,data,h.arg1,h.bytes);
        }
        q::render().pop(h);
    }
    check(exact.empty() || seen==exact.size(),"queue omitted original bytes");
    return carriers;
}
void relay(bool masked) {
    q::role()=q::Role::Vu;
    gif::set_path3_masked(masked);
    q::Header h;
    const std::uint8_t *data;
    unsigned carriers=0, total=0;
    while (q::vu().peek(h,data)) {
        check(h.type==q::kGif && total+h.arg1<=qwc &&
              std::memcmp(data,original.data()+16*total,16*h.arg1)==0,"EE/VU stream was not exact and ordered");
        total+=h.arg1;
        carriers+=bool(cut::trailer(h.arg0,data,h.arg1,h.bytes));
        gif::transfer_queued(h.arg0,data,h.arg1,h.bytes);
        q::vu().pop(h);
    }
    check(total==qwc && carriers==1,"VU did not receive exactly one original transaction plus its neighbors");
    q::outbox().flush();
}
void seed_scene(bool admit) {
    gif::render_reset();
    gs::g_state={};
    auto &s=gs::g_state;
    auto &c=s.ctx[0];
    s.prmodecont=s.colclamp=1; s.texa=0x8000008080ull;
    c.frame=10ull<<16|1ull<<24; c.scissor=639ull<<16|447ull<<48;
    c.xyoffset=x|(std::uint64_t(y)<<32); c.zbuf=280|(10u<<24); c.test=0x30000;
    gpu::hw::scene_extent(640,448,640,448,false);
    if (admit) {
        s.prim=6; gs::Vertex v[2]{};
        v[0].x=x; v[0].y=y; v[1].x=x+640*16; v[1].y=y+448*16;
        for (auto &p:v) { p.r=17; p.g=43; p.b=71; p.a=128; p.z=128; }
        ++gs::g_setup_generation;
        gpu::draw(s,v,2); gpu::flush_all();
        check(gpu::hw::scene_attachment().generation,"production clear did not admit the scene");
    }
    c.zbuf|=1ull<<32;
    c.test=0x5140b; // alpha > 64 / FB_ONLY, GEQUAL, no DATE
    c.tex1=0x260; // base level, bilinear min and mag
    ++gs::g_setup_generation;
}
void compare_state(const gs::State &old) {
    const auto &s=gs::g_state;
    check(std::memcmp(s.ctx,old.ctx,sizeof s.ctx)==0 && std::memcmp(s.queue,old.queue,sizeof s.queue)==0 &&
          s.prim==old.prim && s.count==old.count &&
          s.q==old.q && s.rgbaq==old.rgbaq && s.uv==old.uv && s.fogcol==suffix_value &&
          s.ctx[0].alpha==prefix_value && gif::native_ui_render_ready(),"original GS register/vertex or GIF state was not retired");
}

void reload_second(std::span<const std::uint8_t> tim2) {
    constexpr auto descriptor=table+320, address=tim_address+0x10000;
    check(tim2.size()==assets::effect_tim2_bytes,"fixture lacked the exact eff_2 payload");
    std::copy(tim2.begin(),tim2.end(),g_ram+address);
    st32(stack,tim2.size());
    Cpu loader{};
    set32(loader.r[4],address); set32(loader.r[5],descriptor); set32(loader.r[6],3);
    set32(loader.r[17],descriptor); set32(loader.r[18],address);
    set32(loader.r[29],stack); set32(loader.r[31],0x10cafc);
    assets::foreign_tim(loader);
    check(!assets::session().resident_tim2({assets::eff2_id}),"reload published an uncommitted eff_2");
    const auto sp=stack-80;
    st64(sp+72,0x10cafc); st32(descriptor+0x54,address); st16(descriptor+0x52,1);
    set32(loader.r[29],sp); set32(loader.r[2],1);
    set32(loader.r[16],descriptor+320); set32(loader.r[19],address);
    set32(loader.r[21],1); set32(loader.r[22],3);
    assets::finish_tim2(loader);
    st64(stack,0x12f230);
}

enum class MixedCase { pair, reversed, interleave, unlinked, changed_lane, no_eop, reloaded };
std::vector<std::uint8_t> submit_list(MixedCase which,bool bypass,bool claim,std::span<const std::uint8_t> tim2) {
    constexpr unsigned list=0x1300000, first=assets::eff1_id, second=assets::eff2_id;
    constexpr std::uint64_t tex2=0x20059205dd30b780;
    const bool interleave=which==MixedCase::interleave, unlinked=which==MixedCase::unlinked;
    std::array ids{first,second,0u};
    if (interleave) ids={first,second+1,second};
    if (which==MixedCase::reversed) std::swap(ids[0],ids[1]);
    const unsigned count=interleave ? 3 : 2;
    const auto last=2+count*cut::primitive_qwc, qwc=last+2;
    q::role()=q::Role::Emulation;
    st32(table+320,0); st16(table+320+16,0); st64(table+320+32,tex2);
    st32(table+640,0); st16(table+640+16,0); st16(table+640+0x52,1); st64(table+640+32,material);
    for (unsigned i=0;i<count;++i) {
        const auto record=actor+192*i;
        if (i) std::copy_n(g_ram+actor,192,g_ram+record);
        st32(record,i+1<count && !unlinked ? record+192 : 0); st32(record+4,1);
        st16(record+8,ids[i]);
        const auto setf=[&](unsigned at,float f) { st32(record+at,std::bit_cast<unsigned>(f)); };
        setf(0x10,.512f); setf(0x70,174.91f); setf(0x74,114.71f);
        setf(0xb0,2083.511f-130.f*i); setf(0xb4,2030.927f); setf(0xb8,2293.51f); setf(0xbc,1.f);
        st32(record+0x40,70); st32(record+0x44,20); st32(record+0x48,150); st32(record+0x4c,87+i);
    }
    std::fill_n(g_spr,qwc*16,0);
    put_ad(0,0x42,prefix_value);
    st32(context,packet+32); st32(context+48,2);
    const auto run=[&](unsigned record) {
        st32(list+0x10000+48,record);
        Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
        set32(c.r[4],context); set32(c.r[5],list); set32(c.r[29],stack); set32(c.r[31],0x100000);
        run_particle_list(c,0);
        check(c.pc==0x100000 && c.r[29].w[0]==stack,"retail list did not return");
    };
    run(actor);
    if (unlinked) run(actor+192); // same bytes and bank, different list traversal
    check(ld32(context)==packet+16*last,"retail list did not author the requested records");
    put_ad(last,0x3d,suffix_value);
    const auto lane=packet+16*(2+cut::primitive_qwc)+8;
    if (which==MixedCase::changed_lane) st64(lane,ld64(lane)); // scratch revision only
    if (which==MixedCase::no_eop) st64(packet,ld64(packet)&~0x8000ull); // prior tag shares the first strip's GIF packet
    if (which==MixedCase::reloaded) {
        const auto old=assets::session().resident_tim2({assets::eff2_id});
        reload_second(tim2);
        const auto current=assets::session().resident_tim2({assets::eff2_id});
        check(old && current && old->key==current->key && old->material.generation!=current->material.generation,
              "fixture did not replace eff_2 with a byte-identical new lifetime");
    }
    const std::span<const std::uint8_t> raw(g_spr,qwc*16);
    std::vector<std::uint8_t> exact(raw.begin(),raw.end());
    const bool handled=!bypass && ingress::deliver_ordered(dma,raw,legacy_packet);
    check(handled==claim,"unexpected mixed EE ingress decision");
    if (!handled) legacy_packet(raw.data(),qwc);
    ingress::retire_transfer(dma,raw.size());
    std::fill_n(g_spr,raw.size(),0xcd);
    q::outbox().flush();
    return exact;
}

void check_mixed(std::string_view mode,std::span<const std::uint8_t> tim2) {
    reload_second(tim2);
    const auto first=assets::session().resident_tim2(image_id);
    const auto second=assets::session().resident_tim2({assets::eff2_id});
    check(first && second && first->material.generation!=second->material.generation &&
          first->material.pixels!=second->material.pixels,"retail material leases are not distinct");
    const auto run=[&](MixedCase which,bool claim,unsigned kicks,bool bypass=false) {
        const auto before=gs::primitives_drawn();
        const auto exact=submit_list(which,bypass,claim,tim2);
        check(gs::primitives_drawn()==before,"EE executed a mixed rendering operation");
        check(drain(false,exact)==unsigned(claim) && gs::primitives_drawn()-before==kicks,
              "mixed render did not replace or retain the expected exact strips");
        gpu::flush();
        return exact;
    };
    seed_scene(true);
    const auto original=run(MixedCase::pair,false,4,mode=="mixed");
    const auto state=gs::g_state;
    if (mode!="mixed") return; // both existing route selectors must leave this list original

    seed_scene(true);
    check(run(MixedCase::pair,true,0)==original,"admitted mixed carrier differs from legacy control");
    compare_state(state);
    for (const auto which:{MixedCase::reversed,MixedCase::interleave,MixedCase::unlinked,MixedCase::changed_lane,
                          MixedCase::no_eop,MixedCase::reloaded}) {
        seed_scene(true);
        run(which,false,which==MixedCase::interleave ? 6 : 4);
    }
    // An otherwise valid pair reaches the actual shared render guard before
    // refusing a different packed color/depth target, with original bytes.
    for (const bool color:{false,true}) {
        seed_scene(true);
        if (color) gs::g_state.ctx[0].frame|=1;
        else gs::g_state.ctx[0].zbuf^=1;
        check(run(MixedCase::pair,true,4)==original,"render refusal changed the mixed carrier");
    }
    std::cout<<"retail list 231 -> 232 / WGPU: one 22-QWC carrier, 4 -> 0 kicks; order, interleave, scratch, EOP, reload, and target refusals kept original\n";
}
}
int run_ordered(std::span<const std::uint8_t> tim2) {
    using namespace std::chrono_literals;
    gs::build_tables();
    check(gpu::init(gpu::Mode::primary),"headless WGPU init");
    gpu::hw::Context ctx{gpu::g_device,gpu::g_queue,gpu::g_vram,gpu::g_tables,gpu::g_clut,gpu::g_layout,gpu::g_scale,kGsShader};
    check(gpu::g_pc_scene=gpu::hw::scene_init(ctx),"WGPU scene init");
    check(gpu::hw::authored_scene_init(gpu::g_device,gpu::g_queue),"WGPU authored scene init");
    gs::trace::g_frame=frame_count();
    q::render().start(1<<18);
    const auto *route=std::getenv("AT1_BATTLE_PARTICLE_ORDERED_QA");
    check(route,"fixture must select a particle QA route");
    const std::string_view mode=route;
    check_mixed(mode,tim2);
    if (mode!="1") {
        gpu::wait_idle();
        return 0;
    }
    seed_scene(true);
    const auto begin=gs::primitives_drawn();
    submit_author(true);
    check(drain()==0 && gs::primitives_drawn()-begin==4,"legacy control must execute four exact strip kicks");
    const auto state=gs::g_state;
    gpu::flush();

    // Delay render until EE has finished the entire transaction and reused
    // its scratch. Any synchronous EE receipt dependency times out the test.
    seed_scene(true);
    const auto before=gs::primitives_drawn();
    submit_author();
    check(gs::primitives_drawn()==before,"producer executed a render operation");
    std::this_thread::sleep_for(30ms);
    check(drain()==1 && gs::primitives_drawn()==before,"actual WGPU scene did not replace the four GIF writes");
    compare_state(state);
    gpu::flush();

    for (unsigned refusal=0;refusal<4;++refusal) {
        seed_scene(true);
        if (refusal==2) gpu::g_pc_scene=false;
        const auto old=gs::primitives_drawn();
        if (refusal==3) {
            for (unsigned i=0;i<=cut::max_pending;++i) submit_author();
            scene::layout.fetch_add(1);
            check(drain()==cut::max_pending && gs::primitives_drawn()-old==(cut::max_pending+1)*4,
                  "pool exhaustion did not leave the last DMA original");
            compare_state(state);
            gpu::flush();
            continue;
        }
        submit_author();
        if (refusal==0) scene::layout.fetch_add(1);
        check(drain(refusal==1)==1 && gs::primitives_drawn()-old==4,"refusal did not execute exact original once");
        compare_state(state);
        gpu::g_pc_scene=true;
        gpu::flush();
    }

    // A narrow source scissor cannot be treated as the full world viewport.
    seed_scene(true);
    auto &clip=gs::g_state.ctx[0].scissor;
    clip=(clip&~0xffffffffull) | (623ull<<16) | 16u;
    const auto clipped=gs::primitives_drawn();
    submit_author();
    check(drain()==1 && gs::primitives_drawn()-clipped==4,"narrow GS scissor did not retain the original draw");
    check(clip==((447ull<<48)|(623ull<<16)|16u),"scissor ownership changed");
    gpu::flush();

    // The quad is identical but the native material has no depth writes.
    seed_scene(true);
    gs::g_state.ctx[0].zbuf&=~(1ull<<32);
    const auto writes_depth=gs::primitives_drawn();
    submit_author();
    check(drain()==1 && gs::primitives_drawn()-writes_depth==4,"depth-writing mode did not retain the original draw");
    gpu::flush();

    seed_scene(true);
    const auto target=gpu::hw::scene_attachment();
    gpu::hw::scene_position(gpu::g_commands.size());
    for (unsigned i=0;i<gpu::hw::kSceneAuthoredLimit;++i)
        check(gpu::hw::scene_append(target.generation,std::make_shared<unsigned>(i),
            [](WGPUCommandEncoder,std::span<const void *const>) noexcept {}),"fixture could not fill authored tape");
    // An unrelated prior primitive is still in the compatibility batch.
    // Refusing an optional op for capacity cannot split that batch or submit.
    auto pending=gs::g_state;
    pending.prim=6;
    gs::Vertex quad[2]{};
    quad[0].x=x; quad[0].y=y; quad[1].x=x+320; quad[1].y=y+320;
    for (auto &v:quad) { v.r=7; v.g=29; v.b=43; v.a=128; v.z=200; }
    gpu::draw(pending,quad,2);
    check(!gpu::g_batch.prims.empty(),"fixture lacked a pending compatibility draw");
    const auto pending_words=gpu::g_batch.prims.size(), command_count=gpu::g_commands.size();
    const auto lease=assets::session().resident_tim2(assets::ImageId{binding::eff1_id});
    check(bool(lease),"retail image lease missing");
    source::Evaluation sample{{{2083.f,2030.f,2293.f,1.f},.512f,174.f,115.f,{24,776,264,1016},{70,20,150,87}},.87f};
    const auto group=source::author({x,y,640,448},{},lease->material,std::span(&sample,1));
    check(group && !gpu::draw_authored_scene(*group),"a full authored tape accepted more work");
    check(gpu::g_batch.prims.size()==pending_words && gpu::g_commands.size()==command_count,
          "capacity refusal materialized unrelated legacy work");
    gpu::flush();

    // An immutable authored RGBA draw observes neither the physical latch nor
    // its packed source. Two CLUT loads on either side still execute in order,
    // but need not split into two dispatches at the native draw boundary.
    const auto palette_sequence = [&](bool split) {
        seed_scene(true);
        std::array<std::uint32_t,2048> colors;
        colors.fill(0x60112233u);
        // Above both the packed color and depth footprints of seed_scene.
        constexpr unsigned first_bank=0x3900, second_bank=0x3980;
        wgpuQueueWriteBuffer(gpu::g_queue,gpu::g_vram,first_bank*256,colors.data(),sizeof colors);
        colors.fill(0x70645506u);
        wgpuQueueWriteBuffer(gpu::g_queue,gpu::g_vram,second_bank*256,colors.data(),sizeof colors);
        const auto before_palettes=gpu::g_commands.size();
        gpu::load_clut(std::uint64_t(gs::PSMT8)<<20|std::uint64_t(first_bank)<<37,0);
        check(gpu::g_pre.size()==1 && gpu::g_pre.front().clut,"fixture did not stage the first physical CLUT load");
        if (split) gpu::emit_pre();
        check(gpu::draw_authored_scene(*group),"authored draw did not reach the native tape");
        if (!split) check(gpu::g_commands.size()==before_palettes && gpu::g_pre.size()==1,
                          "an immutable authored draw prematurely split the palette batch");
        gpu::load_clut(std::uint64_t(gs::PSMT8)<<20|std::uint64_t(second_bank)<<37,0);
        gpu::emit_pre();
        const auto palette_dispatches=std::ranges::count(
            std::span(gpu::g_commands).subspan(before_palettes), gpu::kLoadClut, &gpu::Command::pipeline);
        check(palette_dispatches==(split ? 2 : 1),"unexpected physical CLUT dispatch count");
        gpu::flush();
        std::array<std::uint32_t,256> physical{};
        check(gpu::read_back(gpu::g_clut,sizeof physical,physical.data(),
                            std::uint64_t(gpu::g_clut_slot)*gpu::kClutEntries*4),"physical CLUT readback failed");
        return physical;
    };
    const auto separated=palette_sequence(true);
    const auto coalesced=palette_sequence(false);
    if (separated.front()!=0x70645506u || separated!=coalesced) {
        unsigned differing=0;
        for (std::size_t i=0;i<separated.size();++i) differing+=separated[i]!=coalesced[i];
        std::fprintf(stderr,"physical CLUT: split=%08x coalesced=%08x differing=%u\n",
                     separated.front(),coalesced.front(),differing);
        check(false,"the next actual CLUT reader saw different words after the ordered merge");
    }

    seed_scene(true);
    q::vu().start(1<<16);
    const auto passed=gs::primitives_drawn();
    submit_author(); relay(false);
    check(drain()==1 && gs::primitives_drawn()==passed,"unmasked VU relay lost the admitted replacement");
    compare_state(state);
    gpu::flush();

    seed_scene(true);
    const auto old=gs::primitives_drawn();
    submit_author(); relay(true);
    check(drain()==1 && gs::primitives_drawn()==old && gs::g_state.ctx[0].alpha!=prefix_value,
          "masked PATH3 overtaken by original bytes or native draws");
    q::role()=q::Role::Vu;
    gif::set_path3_masked(false); // releases only the first original EOP packet
    gif::vif1_idle(); // ordinary remainder after VIF completes
    check(drain()==0 && gs::primitives_drawn()-old==4,"masked stream did not resume ordinary original order");
    compare_state(state);
    gpu::flush();
    std::cout<<"retail AOT -> original PATH3 / WGPU: 4->0 kicks after delayed renderer (also via VU); stale, unknown, pool full, renderer refusal and masked relay retained original kicks\n";
    gpu::wait_idle();
    return 0;
}
