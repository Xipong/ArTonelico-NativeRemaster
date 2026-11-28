// Test-only: original kinds 0 from DMA/GIF/GS, synthetic VRAM and GS state.
// Included in the transport TU and, separately, after the untouched gpu.cpp.
#include <cassert>
#include <fstream>
#include <span>

namespace battle_midpoint {
using Packet = std::array<std::uint8_t, 176>;
struct Source {
    std::uint32_t frame, address, qwc, offset;
    Packet packet;
};
static_assert(sizeof(Source)==192);
constexpr unsigned width=640, height=448, fbp=32*32, fbw=10, ofx=24000, ofy=32000;
constexpr std::uint64_t tex0=0x20158a4621313540ull; // shared by the two pinned rows
constexpr unsigned tbp=tex0&0x3fff, cbp=(tex0>>37)&0x3fff;
constexpr std::uint32_t backdrop=0x372d2014;
void draw_source(const Source &, bool owned, bool changed_state);
void run(const std::array<Source,3> &, const char *output);
}

#ifdef AT1_HSE_MIDPOINT_TRANSPORT
namespace battle_midpoint {
using namespace ps2;
namespace cap=at1_scene_capture;
std::uint64_t source_frame;

// Own only a single packet in each recorded DMA range, not the unknown retail
// neighbors. All surrounding GS state and the render-queue pump are fixtures.
void draw_source(const Source &s, bool owned, bool changed_state) {
    fresh(2);
    source_frame=s.frame;
    gs::write(0x1a,1);
    gs::write(0x18,ofx|(std::uint64_t(ofy)<<32));
    gs::write(0x40,(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48));
    gs::write(0x42,changed_state ? 0x48 : 0x44); // real change to ALPHA.B
    gs::write(0x3b,0x40); // TEXA.TA0 for the controlled CT16 CLUT
    gs::write(0x46,1);
    gs::write(0x4c,(fbp/32)|(fbw<<16));
    gs::write(0x4e,128ull|(1ull<<32)); // no depth writes
    const unsigned bank=s.address&16383u;
    assert((bank==0||bank==8192) && s.qwc<=512 && s.offset<=s.qwc*16 && 176<=s.qwc*16-s.offset);
    scratch_revision::written(bank,s.qwc*16);
    std::memset(g_spr+bank,0,s.qwc*16);
    std::memcpy(g_spr+bank+s.offset,s.packet.data(),s.packet.size());
    if(owned) {
        cap::BattleHsePacket w{};
        w.source_frame=s.frame;w.scratch_offset=bank+s.offset;w.packet=s.packet;
        w.completed_writes={scratch_revision::snapshot80(w.scratch_offset),
            scratch_revision::snapshot80(w.scratch_offset+80),scratch_revision::snapshot80(w.scratch_offset+96)};
        cap::battle_hse.remember(w);
    }
    dma_fixture::g_ch[2].chcr=1;dma_fixture::deliver(2,s.address,s.qwc);
    flush();
}
}
int main(int argc,char **argv) {
    using namespace battle_midpoint;
    assert(argc==3);
    std::array<Source,3> sources{};
    std::ifstream in(argv[1],std::ios::binary);
    assert(in.read(reinterpret_cast<char *>(sources.data()),sizeof sources) && in.peek()==EOF);
    ps2::gs::build_tables();
    cap::configure(true,+[]{return source_frame;});
    run(sources,argv[2]);
}
#else
#include "ps2/crash.hpp"
namespace ps2 {
Options g_options;
std::uint64_t frame_count(){return 1;}
void native_pointer_presented(std::uint64_t token,bool,bool){assert(!token);}
void native_pointer_presented(std::uint64_t token,bool){assert(!token);}
namespace crash {void enter_thread(Thread){}}
}
namespace ps2::gs { extern std::uint32_t g_off8[64][128]; }
namespace ps2::gs::gpu {
namespace midpoint_fixture = ::battle_midpoint;
namespace {
using Words=std::vector<std::uint32_t>;
using StateBuffers=std::array<Words,8>;
using Sources=std::array<midpoint_fixture::Source,3>;
constexpr std::array<unsigned,6> persistent{0,1,4,5,6,7};

Words read_words(WGPUBuffer b) {
    Words w(wgpuBufferGetSize(b)/4);
    assert(read_replay_buffer(b,w.size()*4,w.data()));
    return w;
}
Words pixels(WGPUBuffer b) {
    const auto vram=read_words(b);
    Words result;
    for(unsigned y=0;y<midpoint_fixture::height;++y)for(unsigned x=0;x<midpoint_fixture::width;++x)
        result.push_back(vram[address32(midpoint_fixture::fbp,midpoint_fixture::fbw,x,y)/4]);
    return result;
}
Words seed_vram() {
    // Patterned, test-authored PSMT8 texels and CT16 palette at the original
    // addresses; retail art and original framebuffer are NOT available here.
    Words v(kMemorySize/4);
    for(unsigned y=0;y<midpoint_fixture::height;++y)for(unsigned x=0;x<midpoint_fixture::width;++x)
        v.at(address32(midpoint_fixture::fbp,midpoint_fixture::fbw,x,y)/4)=midpoint_fixture::backdrop;
    auto *bytes=reinterpret_cast<std::uint8_t *>(v.data());
    for(unsigned y=0;y<256;++y)for(unsigned x=0;x<256;++x) {
        const auto at=midpoint_fixture::tbp*256+8192*(y/64*2+x/128)+g_off8[y%64][x%128];
        assert(at<kMemorySize);
        bytes[at]=(x/5+3*(y/7))%251;
    }
    for(unsigned k=0;k<256;++k) {
        const unsigned j=(k&~24u)|((k&8u)<<1)|((k&16u)>>1);
        const auto at=midpoint_fixture::cbp*256+g_swizzle.at(4096+(j/16)*64+j%16);
        const std::uint16_t c=(5+k%26)|((3+(3*k)%28)<<5)|((7+(7*k)%23)<<10);
        assert(at+2<=kMemorySize);
        std::memcpy(bytes+at,&c,2);
    }
    return v;
}

struct Capture {
    std::uint64_t serial{};
    hse::Slot slot{};
    BenchSubmit sub;
    Words image;
};
struct CaptureFlags {
    bool owned=true, changed_state=false, image=false;
};
Capture capture(const midpoint_fixture::Source &source,const Words &vram,const Words &clut,
                std::uint64_t &last_claim,CaptureFlags flags={}) {
    // Same initial VRAM/CLUT on every source draw, including the raw-packet
    // oracle. Other resources cannot be affected by the admitted command family.
    assert(g_bench.subs.empty());
    wgpuQueueWriteBuffer(g_queue,g_vram,0,vram.data(),vram.size()*4);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,clut.data(),clut.size()*4);
    g_clut_slot=0;g_current_clut={};
    midpoint_fixture::draw_source(source,flags.owned,flags.changed_state);
    flush_all();
    Capture c;
    c.serial=g_serial;
    submit();
    assert(wait_gpu() && !g_replay_refusal && g_bench.subs.size()==1);
    c.sub=std::move(g_bench.subs.front());g_bench.subs.clear();
    if(flags.image)c.image=pixels(g_vram);
    std::lock_guard lock(hse::mutex);
    for(const auto &slot:hse::slots)if(slot.sealed.dma_sequence>last_claim && hse::current(slot.sealed)) {
        assert(!c.slot.sealed.packet_id);
        c.slot=slot;
    }
    if(flags.owned) {
        const auto &claim=c.slot.sealed;
        assert(hse::valid(claim) && claim.address==source.address && claim.qwc==source.qwc && claim.offset==source.offset);
        assert(c.slot.result.complete);
        last_claim=claim.dma_sequence;
    } else assert(!c.slot.sealed.packet_id);
    return c;
}

template<class Block>
bool exact(const Block &b,const Words &w,std::size_t at) {
    return at<=w.size() && b.size()<=w.size()-at && std::equal(b.begin(),b.end(),w.begin()+at);
}

// Regenerate all derived triangle fields from vertices, not by lerping words
// such as the inverse determinant, top-left mask, or the bounding box.
using Shape=std::array<std::uint32_t,kPrimWords>;
std::int64_t area(const hse::Kick &k) {
    const auto &a=k.vertices[0], &b=k.vertices[1], &c=k.vertices[2];
    const auto dx=[&](const auto &p){return std::int64_t(p[0])-a[0];};
    const auto dy=[&](const auto &p){return std::int64_t(p[1])-a[1];};
    return dx(b)*dy(c)-dx(c)*dy(b);
}
bool triangle(const hse::Kick &k,Shape &out) {
    Vertex v[3]{};
    for(unsigned i=0;i<3;++i) {
        const auto &p=k.vertices[i];
        if(p[0]<midpoint_fixture::ofx || p[0]>=midpoint_fixture::ofx+16*midpoint_fixture::width ||
           p[1]<midpoint_fixture::ofy || p[1]>=midpoint_fixture::ofy+16*midpoint_fixture::height || p[2]>0xffffff) return false;
        v[i].x=p[0];v[i].y=p[1];v[i].z=p[2];v[i].u=p[3];v[i].v=p[4];
        v[i].r=p[5]&255;v[i].g=(p[5]>>8)&255;v[i].b=(p[5]>>16)&255;v[i].a=p[5]>>24;
        v[i].q=std::bit_cast<float>(p[6]);v[i].s=std::bit_cast<float>(p[7]);v[i].t=std::bit_cast<float>(p[8]);v[i].f=p[9];
    }
    std::uint32_t rec[kPrimWords]{};
    int box[4];
    if(!prim_setup::triangle(rec,box,v,midpoint_fixture::ofx,midpoint_fixture::ofy,1.f,(midpoint_fixture::width-1)<<16,(midpoint_fixture::height-1)<<16,
                             true,false))return false; // PRE/PRIM=0x154, FST, flat
    rec[2]=unsigned(box[0])|(unsigned(box[1])<<16);
    rec[3]=unsigned(box[2])|(unsigned(box[3])<<16);
    std::copy(std::begin(rec),std::end(rec),out.begin());
    return true;
}

const std::uint32_t *params(const BenchSubmit &sub) {
    if(sub.commands.size()!=2 || sub.commands[0].pipeline!=kLoadClut || sub.commands[1].pipeline!=kRaster ||
       sub.commands[0].param!=0 || sub.commands[1].param!=1 || sub.commands[0].mip || sub.commands[1].mip ||
       sub.params.size()!=2*kParamStride/4 || !sub.cache_writes.empty())return nullptr;
    const auto *p=sub.params.data()+kParamStride/4;
    const auto &cmd=sub.commands.back();
    if(p[0]>p[1] || p[1]>sub.arena.size() || p[2]>p[0] || p[0]-p[2]!=kSetupWords+1 || // arena_append adds one guard word
       p[1]-p[0]<2 || !p[3] || p[3]>(p[1]-p[0]-2)/2 || p[4]!=p[0]+2*p[3]+2 ||
       p[5] || p[6] || p[9]!=~0u || p[10]!=~0u ||
       cmd.x!=std::min(p[3],1024u) || cmd.y!=(p[3]+1023)/1024)return nullptr;
    return p;
}

enum class Reject { ok, ownership, topology, state };
Reject qualify(const Capture &c) {
    if(!hse::valid(c.slot.sealed) || !hse::current(c.slot.sealed) || !c.slot.result.complete)return Reject::ownership;
    const auto &[first,second]=c.slot.result.kicks;
    if(c.slot.result.count!=2 || first.xyz2_ordinal!=3 || second.xyz2_ordinal!=4 ||
       first.vertices[1]!=second.vertices[0] || first.vertices[2]!=second.vertices[1])
        return Reject::topology;
    const auto *p=params(c.sub);
    if(!p || c.sub.arena.size()-p[1]!=2*kPrimWords)return Reject::state;
    for(unsigned i=0;i<2;++i) {
        const auto &r=c.slot.raster[i];
        if(r.stage!=hse::RasterStage::completed || r.submission!=c.serial || r.command!=1 || r.param!=1 ||
           r.batch_count!=2 || r.batch_first!=p[1] || r.word!=p[1]+i*kPrimWords ||
           r.x!=c.sub.commands[1].x || r.y!=c.sub.commands[1].y || !exact(r.shape,c.sub.arena,r.word) ||
           !exact(r.setup,c.sub.arena,p[2]) || !exact(r.params,c.sub.params,kParamStride/4))return Reject::ownership;
        Shape check{};
        if(c.slot.result.kicks[i].tex0!=midpoint_fixture::tex0 || !triangle(c.slot.result.kicks[i],check) || check!=r.shape)
            return Reject::topology; // also refuses special shape flags and setup indices
    }
    return Reject::ok;
}

Reject sample(const Capture &a,const Capture &b,BenchSubmit &out) {
    if(const auto why=qualify(a);why!=Reject::ok)return why;
    if(const auto why=qualify(b);why!=Reject::ok)return why;
    if(a.serial>=b.serial || a.slot.sealed.dma_sequence>=b.slot.sealed.dma_sequence)return Reject::ownership;
    const auto *p=params(a.sub),*q=params(b.sub);
    const auto &ca=a.sub.commands.front(),&cb=b.sub.commands.front();
    if(ca.x!=cb.x || ca.y!=cb.y || !std::equal(a.sub.params.begin(),a.sub.params.begin()+kParamStride/4,b.sub.params.begin()) ||
       p[0]!=q[0] || !std::equal(a.sub.arena.begin(),a.sub.arena.begin()+p[0],b.sub.arena.begin()))return Reject::state;
    for(unsigned i=0;i<kParamStride/4;++i)if(i!=1&&i!=3&&i!=4&&p[i]!=q[i])return Reject::state;

    std::array<std::uint32_t,2*kPrimWords> records{};
    for(unsigned i=0;i<2;++i) {
        const auto &u=a.slot.result.kicks[i],&v=b.slot.result.kicks[i];
        auto mid=u;
        for(unsigned j=0;j<3;++j)for(unsigned field=0;field<10;++field) {
            const auto x=u.vertices[j][field],y=v.vertices[j][field];
            if(field>=3) { if(x!=y)return Reject::state; }
            else {
                // Only a small correspondence on the original integer grids.
                if(std::max(x,y)-std::min(x,y)>256)return Reject::topology;
                mid.vertices[j][field]=(x+y)/2;
            }
        }
        const auto sign=[](auto n){return (n>0)-(n<0);};
        if(!area(mid) || sign(area(u))!=sign(area(mid)) || sign(area(v))!=sign(area(mid)))return Reject::topology;
        Shape record{};
        if(!triangle(mid,record))return Reject::topology;
        std::copy(record.begin(),record.end(),records.begin()+i*kPrimWords);
    }
    auto candidate=a.sub;
    auto &arena=candidate.arena;
    arena.resize(p[0]);
    const auto lists=tiles::build_now(records.data(),2,[](void *ctx,std::size_t n){
        auto &words=*static_cast<Words *>(ctx);
        const auto offset=words.size();words.resize(offset+n);return words.data()+offset;
    },&arena);
    assert(lists.tiles && lists.words==arena.size()-p[0]);
    auto *r=candidate.params.data()+kParamStride/4;
    r[1]=arena.size();r[3]=lists.tiles;r[4]=p[0]+2*lists.tiles+2;
    arena.insert(arena.end(),records.begin(),records.end());
    auto &cmd=candidate.commands.back();cmd.x=std::min(lists.tiles,1024u);cmd.y=(lists.tiles+1023)/1024;
    out=std::move(candidate);
    return Reject::ok;
}

void write_pixels(const char *path,std::initializer_list<const Words *> images) {
    std::ofstream out(path,std::ios::binary);
    for(const auto *p:images)out.write(reinterpret_cast<const char *>(p->data()),p->size()*4);
    assert(out.good());
}

void run_midpoint(const Sources &sources,const char *output) {
    assert(init(Mode::primary,nullptr) && g_scale==1 && g_tile==16 && g_replay_verify);
    const auto vram=seed_vram();
    const Words clut(wgpuBufferGetSize(g_clut)/4);
    wgpuQueueWriteBuffer(g_queue,g_vram,0,vram.data(),vram.size()*4);
    wgpuQueueWriteBuffer(g_queue,g_clut,0,clut.data(),clut.size()*4);
    bench_start();assert(g_replay && g_replay->ready() && g_bench.capturing);
    std::uint64_t claim=0;
    const auto a=capture(sources[0],vram,clut,claim,{.image=true});
    const auto b=capture(sources[1],vram,clut,claim,{.image=true});
    const auto changed=capture(sources[1],vram,clut,claim,{.changed_state=true});
    auto adc=sources[1];adc.packet.at(48+2*32+29)|=0x80; // ADC of third XYZ2
    const auto topology=capture(adc,vram,clut,claim);
    const auto unowned=capture(sources[1],vram,clut,claim,{.owned=false});
    const auto oracle=capture(sources[2],vram,clut,claim,{.owned=false,.image=true});
    g_bench.capturing=false;

    BenchSubmit mid;
    assert(qualify(a)==Reject::ok && qualify(b)==Reject::ok && qualify(changed)==Reject::ok);
    assert(sample(a,changed,mid)==Reject::state && mid.commands.empty());
    assert(topology.slot.result.count==1 && topology.slot.result.kicks[0].xyz2_ordinal==4 &&
           topology.slot.raster[1].stage==hse::RasterStage::completed);
    assert(sample(a,topology,mid)==Reject::topology && mid.commands.empty());
    assert(unowned.sub.params==b.sub.params && unowned.sub.arena==b.sub.arena);
    assert(sample(a,unowned,mid)==Reject::ownership && mid.commands.empty());
    auto foreign=b;foreign.slot.raster[1].submission=a.serial;
    assert(sample(a,foreign,mid)==Reject::ownership && mid.commands.empty());
    assert(sample(a,b,mid)==Reject::ok);
    // Same independently source-rasterized packet, including real tile words.
    assert(mid.params==oracle.sub.params && mid.arena==oracle.sub.arena);
    const auto *ap=params(a.sub),*mp=params(mid);
    assert(ap && mp);
    const auto atiles=std::span(a.sub.arena).subspan(ap[0],ap[1]-ap[0]);
    const auto mtiles=std::span(mid.arena).subspan(mp[0],mp[1]-mp[0]);
    assert(!std::equal(atiles.begin(),atiles.end(),mtiles.begin(),mtiles.end()));

    const std::array<WGPUBuffer,8> live{g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded};
    StateBuffers before;
    for(auto i:persistent)before[i]=read_words(live[i]);
    const auto replay=[](const BenchSubmit &sub){
        assert(g_replay->run(std::span(&sub,1),[](const Command &c){return pipeline_of(c);}) && wait_gpu());
        return pixels(g_replay->working(0));
    };
    assert(replay(a.sub)==a.image && replay(b.sub)==b.image);
    const auto actual=replay(mid);
    assert(actual==oracle.image && actual!=a.image && actual!=b.image);
    // Keep midpoint geometry but use the old tile lists/dispatch: it must fail
    // the RGB oracle, proving that endpoint bins are not reusable here.
    auto stale=a.sub;
    std::copy_n(mid.arena.begin()+mp[1],2*kPrimWords,stale.arena.begin()+ap[1]);
    const auto bad=replay(stale);
    assert(bad!=actual && replay(mid)==actual);
    for(auto i:persistent)assert(read_words(live[i])==before[i]);
    hse::reset(false);
    BenchSubmit retired;
    assert(sample(a,b,retired)==Reject::ownership && retired.commands.empty());
    write_pixels(output,{&a.image,&b.image,&oracle.image,&actual,&bad});
    std::printf("PASS kind=0 HSE: tiles left/mid/right=%u/%u/%u; six live GS bindings unchanged; no surface\n",
                ap[3],mp[3],params(b.sub)[3]);
}
}
}
void battle_midpoint::run(const std::array<Source,3> &sources,const char *output) {
    ps2::gs::gpu::run_midpoint(sources,output);
}
#endif
