// Real title source adapter -> render command tape -> native raster/scanout.
#include "gs/gpu/gpu.cpp"
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace {
unsigned rgb_only_passes;
bool observe;
}
extern "C" WGPURenderPassEncoder __real_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder, const WGPURenderPassDescriptor *);
extern "C" WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder enc, const WGPURenderPassDescriptor *d) {
    if (observe && d && d->colorAttachmentCount==1 && !d->depthStencilAttachment && d->colorAttachments[0].loadOp==WGPULoadOp_Load)
        ++rgb_only_passes;
    return __real_wgpuCommandEncoderBeginRenderPass(enc,d);
}

namespace ps2::gs::gpu {
void need(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
void test_title_whole() {
    build_tables(); need(init(Mode::primary) && g_pc_scene,"headless GPU title pipeline");
    constexpr unsigned logical_w=640, logical_h=448;
    std::array<std::vector<std::uint8_t>,2> rgb;
    for (unsigned coat=0;coat<2;++coat) {
        rgb[coat].resize(at1_title_backdrop::rgb_bytes);
        for (unsigned y=0;y<logical_h;++y) for (unsigned x=0;x<logical_w;++x) {
            const auto at=at1_title_backdrop::rgb_offset(x,y);
            rgb[coat][at]=(3*x+19*y+37*coat)&255;
            rgb[coat][at+1]=(13*x+7*y+82*coat)&255;
            rgb[coat][at+2]=(5*x+11*y+97*coat)&255;
        }
    }
    const auto render=[&](unsigned w,unsigned h,bool linear,bool split,unsigned tick) {
        hw::scene_reset(); hw::scene_extent(w,h,logical_w,logical_h,false);
        const auto solid=[&](unsigned x,unsigned y,unsigned right,unsigned bottom,unsigned rgba) {
            State s{}; s.prim=6; s.prmodecont=s.colclamp=1;
            auto &c=s.ctx[0]; c.frame=0x10a0000; c.zbuf=1ull<<32; c.scissor=(639ull<<16)|(447ull<<48);
            Vertex v[2]{}; v[0].x=x*16; v[0].y=y*16; v[1].x=right*16; v[1].y=bottom*16;
            for (auto &p:v) { p.r=rgba; p.g=rgba>>8; p.b=rgba>>16; p.a=rgba>>24; }
            ++g_setup_generation; draw(s,v,2); flush_all();
        };
        solid(0,0,logical_w,logical_h,0x70531923);
        submit();
        State s{}; s.prim=0x156; s.prmodecont=s.colclamp=1; s.texa=128;
        auto &c=s.ctx[0]; c.frame=0x10a0000; c.zbuf=1ull<<32; c.test=0x30000;
        c.scissor=(639ull<<16)|(447ull<<48); c.tex1=linear ? 0x60 : 0;
        c.tex0=0x3000ull|(10ull<<14)|(1ull<<20)|(10ull<<26)|(5ull<<30); c.alpha=0x44;
        at1_title_backdrop::Plan plan;
        plan.count=2; plan.tex0=c.tex0;
        plan.layers[0]={rgb[0],0x80808080u}; plan.layers[1]={rgb[1],0x64608068u};
        need(prepare_title(s,plan),"authenticate immutable title pair");
        Vertex v[2]{};
        v[0].u=v[0].v=8; v[1].x=logical_w*16; v[1].y=32*16; v[1].u=logical_w*16+8; v[1].v=520;
        rgb_only_passes=0; observe=true;
        for (unsigned i=0;i<2;++i) {
            auto tint=plan.layers[i].rgba;
            for (auto &p:v) { p.r=tint; p.g=tint>>8; p.b=tint>>16; p.a=tint>>24; }
            need(draw_title_sprite(s,v,2),"submit original ordered title kick");
            if (!i && split) submit(); // hard boundary: this exact original op was already consumed
        }
        solid(16,12,32,36,0x80397ce1); // later HUD analogue, not part of the title fusion
        const auto receipt=hw::scene_picture({0,10,1,0,0,logical_w,logical_h,0,false,false,tick},true,true);
        need(receipt.width==w && receipt.height==h,"actual native title source size");
        const unsigned pitch=(w*4+255)&~255u;
        const auto dst=make_buffer(std::uint64_t(pitch)*h,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        hw::scene_position(static_cast<unsigned>(g_commands.size())); hw::scene_seal(dst,pitch);
        submit(); observe=false;
        std::vector<std::uint32_t> result(pitch/4*h);
        need(read_back(dst,result.size()*4,result.data()),"read authored title color");
        wgpuBufferRelease(dst);
        need((result[(24*h/logical_h)*pitch/4+24*w/logical_w]&0xffffffu)==0x397ce1u,"later HUD was not preserved");
        return std::pair{std::move(result),rgb_only_passes};
    };
    for (const auto extent : {std::array<unsigned,2>{997,701},{640,448}}) for (const bool linear:{false,true}) {
        const auto [w,h]=extent;
        const auto [reference,ordinary]=render(w,h,linear,true,42);
        const auto [candidate,fused]=render(w,h,linear,false,43);
        std::cout<<"title texture filter="<<linear<<" RGB-only passes control="<<ordinary<<" fused="<<fused<<'\n';
        need(ordinary==0 && fused==unsigned(!linear),"point fusion or bilinear fallback took the wrong route");
        const unsigned stride=(w*4+255)/256*64;
        unsigned different=0;
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const auto actual=candidate[y*stride+x], expected=reference[y*stride+x];
            if (actual==expected) continue;
            if (!different++) std::cout<<"first at "<<x<<','<<y<<": "<<std::hex<<expected<<" -> "<<actual<<std::dec<<'\n';
        }
        std::cout<<"RGBA differences="<<different<<'\n';
        need(!different,"fused title RGBA differs from ordinary ordered draws");
    }
    wgpuDevicePoll(g_device,true,nullptr);
    std::cout<<"PASS real title two-kick fusion, full RGBA and later HUD parity\n";
}
}

int main() try { ps2::gs::gpu::test_title_whole(); }
catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
