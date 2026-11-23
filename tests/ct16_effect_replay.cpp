// Offscreen compute painter only. Input ABI and provenance are checked by the Python driver.
#ifndef CT16_REPLAY_GPU_CPP
#define CT16_REPLAY_GPU_CPP "gs/gpu/gpu.cpp"
#endif
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <stdexcept>
namespace ct16 {
int scale;
std::uint64_t frame;
struct Refusal { const char *reason; };
void model(bool ok, const char *why) { if (!ok) throw Refusal{why}; }
bool forensic=false;
bool compact_scratch=false, clipped=false, appended=false;
char active=0;
const char *boundary="end";
unsigned event=0;
struct Batch { unsigned event, count, tiles, snapshot; const char *reason; };
std::vector<Batch> batches;
}
#include CT16_REPLAY_GPU_CPP
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
void need(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Event { char op; std::uint64_t tex0{}, texclut{}; State st{}; Vertex v[2]{}; U generation{}; };
void take(std::istream &f, void *p, size_t n) { need(bool(f.read(static_cast<char*>(p),n)),"truncated input"); }
void read_words(const std::string &file, std::vector<U> &out) {
    std::ifstream f(file,std::ios::binary); take(f,out.data(),out.size()*4); need(f.peek()==EOF,"extra input words");
}
void save(const std::string &file, const std::vector<U> &v) {
    std::ofstream f(file,std::ios::binary); f.write(reinterpret_cast<const char*>(v.data()),v.size()*4); f.close(); need(bool(f),"output write");
}
static_assert(std::endian::native==std::endian::little && sizeof(Vertex)==40 && sizeof(State)==2536);
int run(const std::string &dir, const std::string &mode, const std::string &out,
        const std::string &projection, const std::vector<unsigned> &cuts) {
    const bool scalar=mode=="scalar", audit=mode=="scalar-audit", red=mode=="near-negative";
    const bool force=mode=="observed" || mode=="force-one" || mode=="probe" || mode=="recorded" || red;
    const bool fixture=dir.starts_with("--synthetic");
    build_tables(); need(init(Mode::primary),"headless WGPU initialization");
    std::vector<U> memory(kMemorySize/4*g_scale*g_scale), pal(512); std::vector<Event> events;
    const bool alias=dir=="--synthetic-alias", inert=dir=="--synthetic-inert", feedback=dir=="--synthetic-feedback";
    if (fixture) {
        // Controlled non-retail data; overlapping sprites make source order observable.
        std::fill(memory.begin(),memory.end(),0x80202020);
        for (U i=0;i<pal.size();i++) pal[i]=0x80550000+i;
        for (U i=0;i<32;i++) {
            auto base=0x3000+(i&1)*0x100;
            for (U j=0;j<16;j++) memory[g_scale*g_scale*(address32(base,1,j&7,j>>3)/4)]=0x80002000+16*i+j;
            memory[g_scale*g_scale*(address32(0x3400,1,0,0)/4)]=0xffff8001;
            Event d{'D'}; d.generation=i+1; d.st.prmodecont=d.st.colclamp=1; d.st.prim=0x156; d.st.texa=128ull<<32|128;
            auto &c=d.st.ctx[0]; c.tex0=(std::uint64_t(base)<<37)|(1ull<<34)|(2ull<<20)|(1ull<<14)|0x3400;
            c.frame=(1ull<<24)|(10ull<<16)|140; c.zbuf=(1ull<<32)|280;
            c.scissor=(639ull<<16)|(447ull<<48); c.test=(1ull<<16)|(1ull<<17); c.tex1=(1ull<<5)|(1ull<<6);
            c.alpha=0x44; // (Cs-Cd)*As+Cd
            for (U j=0;j<2;j++) { auto &v=d.v[j]; v.x=(i+j*8)*16; v.y=j*5*16; v.z=128; v.q=1; v.r=16+i*3; v.g=v.b=v.a=64; }
            // Change only the source of the final palette read. Both sides
            // still draw the same direct-color sprites. The alias reads an
            // earlier raster's actual CT24 color at (0,0), so hoisting the
            // load across that write must be observable in slot entry zero.

            if (alias && i==31) c.tex0=(c.tex0&~(0x3fffull<<37)) | (std::uint64_t(140*32)<<37);
            if (feedback && i==31) c.tex0=(c.tex0&~0x3fffull)|(140*32);
            if (dir=="--synthetic-depth") c.zbuf &= ~(1ull<<32);
            if (inert) c.frame|=0xffffffffull<<32;
            if (!inert && !feedback) events.push_back({'L',c.tex0,0});
            events.push_back(d);
        }
        save(out+"/before.vram",memory); save(out+"/before.clut",pal);
        std::ofstream f(out+"/events.bin",std::ios::binary);
        for(const auto &e:events) {
            f.put(e.op);
            auto put=[&](const auto &v){ f.write(reinterpret_cast<const char*>(&v),sizeof(v)); };
            if(e.op=='L') { put(e.tex0); put(e.texclut); }
            else { put(e.generation); put(e.st); put(e.v); }
        }
        f.close(); need(bool(f),"synthetic event write");
    } else {
        read_words(dir+"/before.vram",memory); read_words(dir+"/before.clut",pal);
        std::ifstream f(dir+"/events.bin",std::ios::binary); need(bool(f),"events.bin");
        for(int op;(op=f.get())!=EOF;) {
            Event e{char(op)};
            if(op=='L') { take(f,&e.tex0,8); take(f,&e.texclut,8); }
            else if(op=='D') { take(f,&e.generation,4); take(f,&e.st,sizeof(e.st)); take(f,e.v,sizeof(e.v)); }
            else throw std::runtime_error("not a load_clut/draw-only slice");
            events.push_back(e);
        }
    }
    need(g_scale==unsigned(ct16::scale),"wrong actual GPU scale");
    unsigned draws=0,loads=0;
    for(const auto &e:events) {
        if(e.op=='L') { ++loads; continue; }
        const auto attr=e.st.prmodecont&1 ? e.st.prim : (e.st.prim&7)|(e.st.prmode&~7ull);
        const auto &c=e.st.ctx[attr>>9&1];
        need((attr&0x17)==0x16 && ((c.tex0>>20)&63)==PSMCT16 && ((c.frame>>24)&63)==PSMCT24,"not a textured CT16 sprite on CT24");
        ++draws;
    }
    need(draws==32,"expected 32 consecutive kicks");
    for(auto cut:cuts) need(cut>1 && cut<=events.size(),"cut outside trace");
    if(force) ct16::model(loads<kClutSubmitLoads,"unmodelled CLUT slot epoch");
    unsigned changed_load=0, original_cbp=0, control_cbp=0;
    if(red) {
        // Keep every draw and the complete incoming state. Move only the last
        // (observable) CLUT source by one CBP bit; direct CT16 has no palette read.
        const auto last=std::find_if(events.rbegin(),events.rend(),[](const Event &e){return e.op=='L';});
        need(last!=events.rend(),"near-negative requires a recorded CLUT load");
        changed_load=static_cast<unsigned>(last.base()-events.begin());
        original_cbp=(last->tex0>>37)&0x3fffu;
        last->tex0^=1ull<<37;
        control_cbp=(last->tex0>>37)&0x3fffu;
    }
    write_state(memory,g_scale,pal);
    const auto sn=g_dispatches[kSnapshot], reused=g_clut_reused;
    const auto r=g_dispatches[kRaster], l=g_dispatches[kLoadClut], s=g_submits, q=g_clut_requests;
    std::fstream records;
    if(!fixture && (scalar || force)) {
        records.open(projection,std::ios::binary|(scalar ? std::ios::out|std::ios::trunc : std::ios::in));
        need(bool(records),"scalar operand file");
    }
    ct16::forensic=force;
    std::vector<unsigned> clipped, admitted;
    std::vector<U> audit_next(audit ? memory.size() : 0);
    std::vector<std::pair<unsigned,std::size_t>> audit_deltas;
    for(auto &e:events) {
        ++ct16::event;
        if(std::find(cuts.begin(),cuts.end(),ct16::event)!=cuts.end()) { ct16::boundary="requested split"; flush_all(); }
        ct16::active=e.op;
        if(e.op=='L') { load_clut(e.tex0,e.texclut); ct16::active=0; continue; }
        g_setup_generation=e.generation; ct16::clipped=ct16::appended=false; draw(e.st,e.v,2);
        ct16::active=0;
        need(ct16::clipped != ct16::appended,"draw unclassified by staged GS coverage observer");
        (ct16::clipped ? clipped : admitted).push_back(ct16::event);
        if(!fixture && (scalar || force)) {
            // The forced batch must use exactly the scalar shader operands, including
            // scale-dependent source flags. Only local setup index and unused direct
            // texture CLUT slot may differ. An identically clipped draw has no
            // shader operands; unknown, wrapped or z-writing draws still refuse.
            std::array<U,1+kPrimWords+kSetupWords+kMipWords> words{};
            if(ct16::appended) {
                need(g_batch.prims.size()>=kPrimWords,"appended primitive not in batch");
                auto p=g_batch.prims.data()+g_batch.prims.size()-kPrimWords; auto si=p[0];
                words[0]=1;
                std::copy_n(p,kPrimWords,words.begin()+1); words[1]=0;
                std::copy_n(g_batch.setups.data()+si*kSetupWords,kSetupWords,words.begin()+1+kPrimWords);
                words[1+kPrimWords+22]=0;
                std::copy_n(g_batch.mips.data()+si*kMipWords,kMipWords,words.end()-kMipWords);
            }
            if(scalar) { records.write(reinterpret_cast<const char*>(words.data()),sizeof(words)); need(bool(records),"save scalar operands"); }
            else {
                decltype(words) expected; take(records,expected.data(),sizeof(expected));
                ct16::model(words==expected,"different scalar coverage or shader operands");
                if (ct16::clipped) continue;
                const auto &b=g_batch;
                auto area=[&](U bp,U psm){ return pages(bp,b.fbw,psm,b.minx,b.miny,b.maxx,b.maxy); };
                const auto fb=area(b.fbp,b.fpsm), z=area(b.zbp,b.zpsm);
                if (b.zwrite || b.maxx>=int(b.fbw*64) || fb.hi>kMemorySize ||
                    (b.zte && (z.hi>kMemorySize || fb.overlaps(z.lo,z.hi)))) {
                    std::cerr<<"ct16 proof decline: event="<<ct16::event<<" depth_write="<<b.zwrite<<" depth_test="<<b.zte
                             <<" color_bytes="<<fb.lo<<':'<<fb.hi<<" depth_bytes="<<z.lo<<':'<<z.hi
                             <<" maxx="<<b.maxx<<" row_width="<<b.fbw*64<<'\n';
                    ct16::model(false,"unmodelled depth or target alias");
                }
            }
        }
        if(scalar || audit) { ct16::boundary="scalar after D"; flush_all(); }
        if(audit && ct16::appended) {
            submit(); need(wait_gpu() && read_back(g_vram,audit_next.size()*4,audit_next.data()),"scalar audit readback");
            std::size_t changed=0;
            for(std::size_t i=0;i<memory.size();++i) changed+=memory[i]!=audit_next[i];
            audit_deltas.emplace_back(ct16::event,changed);
            memory.swap(audit_next);
        }
    }
    ++ct16::event; ct16::boundary="end"; flush_all();
    if(force) {
        if (!fixture) need(records.peek()==EOF,"extra scalar operand words");
        ct16::model(!g_pc_scene && !g_hd.enabled() && g_submits==s,"unmodelled native work or intermediate submit");
        for(const auto &c:g_commands) ct16::model(c.pipeline==kLoadClut || c.pipeline==kSnapshot || c.pipeline==kRaster,"unmodelled commands");
        ct16::model((mode!="force-one" && !red) || ct16::batches.size()==1,"not exactly one raster");
    }
    submit(); need(wait_gpu(),"GPU completion");
    const auto rasters=g_dispatches[kRaster]-r, cluts=g_dispatches[kLoadClut]-l, submits=g_submits-s;
    need(g_clut_requests-q==loads && rasters==ct16::batches.size(),"dispatch/event counts disagree");
    std::vector<U> result(memory.size()), latch(512);
    need(read_back(g_vram,result.size()*4,result.data()) && read_back(g_clut,512*4,latch.data(),std::uint64_t(g_clut_slot)*512*4),"raw GPU readback failed");
    if(alias) {
        const auto pixel=address32(140*32,10,0,0)/4*g_scale*g_scale;
        need(result[pixel]!=memory[pixel] && latch[0]==result[pixel],"synthetic CLUT did not sample the preceding color write");
    }
    const auto base=fixture?out+"/after":out;
    save(base+".vram",result); save(base+".clut",latch);
    WGPUAdapterInfo adapter = WGPU_ADAPTER_INFO_INIT;
    need(wgpuAdapterGetInfo(g_adapter,&adapter)==WGPUStatus_Success,"adapter identity");
    std::cout<<"{\"draws\":"<<draws<<",\"loads\":"<<loads<<",\"rasters\":"<<rasters<<",\"cluts\":"<<cluts<<",\"clut_reused\":"<<(g_clut_reused-reused)
             <<",\"snapshots\":"<<(g_dispatches[kSnapshot]-sn)<<",\"submits\":"<<submits
             <<",\"scratch_bytes\":"<<wgpuBufferGetSize(g_scratch)<<",\"field_word_offsets\":["<<field_base(0)<<','<<field_base(1)<<']'
             <<",\"storage_binding_limit\":"<<g_video_limits.maxStorageBufferBindingSize<<",\"software_adapter\":"<<(adapter.adapterType==WGPUAdapterType_CPU ? "true" : "false")
             <<",\"backend\":\""<<g_shader_backend<<"\",\"adapter_vendor_id\":"<<adapter.vendorID<<",\"adapter_device_id\":"<<adapter.deviceID;
    wgpuAdapterInfoFreeMembers(adapter);
    auto dump=[&](const char *name,const std::vector<unsigned> &v) {
        std::cout<<",\""<<name<<"\":[";
        for (unsigned i=0;i<v.size();++i) std::cout<<(i ? "," : "")<<v[i];
        std::cout<<']';
    };
    dump("clipped_draw_events",clipped); dump("admitted_draw_events",admitted);
    if(red) std::cout<<",\"mutation\":{\"event\":"<<changed_load<<",\"tex0_cbp_base\":"<<original_cbp<<",\"tex0_cbp_control\":"<<control_cbp<<'}';
    if(audit) {
        std::cout<<",\"scalar_step_different_u32\":[";
        bool first=true;
        for (auto [event,changed] : audit_deltas) {
            std::cout<<(first ? "" : ",")<<"{\"event\":"<<event<<",\"different_u32\":"<<changed<<'}';
            first=false;
        }
        std::cout<<']';
    }
    std::cout<<",\"raster_batches\":[";
    bool first=true;
    for(auto b:ct16::batches) { if(!first) std::cout<<','; first=false;
        std::cout<<"{\"event\":"<<b.event<<",\"prims\":"<<b.count<<",\"tiles\":"<<b.tiles<<",\"snapshot_words\":"<<b.snapshot<<",\"reason\":\""<<b.reason<<"\"}"; }
    std::cout<<"]}\n";
    return 0;
}
}}
int main(int argc,char **argv) {
    try { if(argc<7) return 2;
        ct16::scale=std::stoi(argv[4]); ct16::frame=std::stoull(argv[5]);
        std::vector<unsigned> cuts; for(int i=7;i<argc;i++) cuts.push_back(std::stoul(argv[i]));
        return ps2::gs::gpu::run(argv[1],argv[2],argv[3],argv[6],cuts); }
    catch(const ct16::Refusal &e) { std::cout<<"{\"refused\":\""<<e.reason<<"\",\"event\":"<<ct16::event<<"}\n"; return 0; }
    catch(const std::exception &e) { std::cerr<<"ct16 replay: "<<e.what()<<'\n'; return 1; }
}
