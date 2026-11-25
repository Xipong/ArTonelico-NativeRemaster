// Replay authenticated retail draws through the production scene recorder.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main
#include "at1_battle_numbers.hpp"
#include "at1_ui_coordinates.hpp"

namespace ps2::gs::gpu::hw {
namespace {
struct Draw {
    unsigned attr, rgba;
    std::array<int,8> xyuv;
};

int battle_hud(const std::string &atlas,const std::string &rows,const std::string &out) {
    std::ifstream file(atlas,std::ios::binary), source(rows);
    constexpr unsigned atlas_words=256*128;
    std::vector<unsigned> image(atlas_words+24);
    file.read(reinterpret_cast<char *>(image.data()),atlas_words*4);
    check(bool(file) && file.peek()==EOF,"complete stock atlas");
    std::uint64_t tex0;
    check(bool(source >> tex0),"captured TEX0");
    std::vector<Draw> commands;
    for (Draw d{}; source >> d.attr >> d.rgba;) {
        for (auto &x : d.xyuv) source >> x;
        check(bool(source),"complete draw record");
        commands.push_back(d);
    }
    check(commands.size()==88 || commands.size()==89,"complete retail HUD draws");
    std::array<unsigned,24> materials{~0u,0,0,0,0,0,0,0,
        0,256,128,0,0,256,128,4,~0u,0,0,0,0,0,0,0};
    std::copy(materials.begin(),materials.end(),image.begin()+atlas_words);
    namespace nums=at1::battle_numbers;
    const unsigned num_begin=commands.size()==89 ? 20 : 61;
    const unsigned digits=commands.size()==89 ? 3 : 4;
    const unsigned num_end=num_begin+digits*2+1;
    const auto field=[&](unsigned first) {
        nums::Field out{{{},digits},commands[first].xyuv[0],commands[first].xyuv[1],16};
        for (unsigned i=0;i<digits;++i) {
            const auto &r=commands[first+i];
            for (char ch='0';ch<='9';++ch) {
                const auto g=nums::glyph(nums::Kind::stats,ch);
                if (r.xyuv[4]==int(g.u*16+8) && r.xyuv[5]==int(g.v*16+8)) out.number.chars[i]=ch;
            }
            check(out.number.chars[i] && r.rgba==0x80808080 && r.xyuv[0]==out.x+int(i)*9*16 && r.xyuv[1]==out.y,
                  "retail numeric field provenance");
        }
        return out;
    };
    const auto row=nums::pair(field(num_begin),field(num_begin+digits+1));
    check(row && row->delimiter_x()==commands[num_begin+digits].xyuv[0] &&
          commands[num_begin+digits].xyuv[4]==3368 && commands[num_begin+digits].xyuv[5]==1144,
          "retail complete HP pair");
    at1::native_ui::Canvas canvas{row->current.x/16,row->current.y/16,row->width(),row->height(),
        std::vector<unsigned>(row->width()*row->height())};
    canvas.textured_state=true;
    check(nums::paint(*row,[&](unsigned x,unsigned y) {return image[y*256+x];},canvas.rgba),"actual typed row pixels");
    const unsigned ink_offset=unsigned(image.size());
    image.insert(image.end(),canvas.rgba.begin(),canvas.rgba.end());

    Device gpu;
    ps2::gs::build_tables();
    std::vector<unsigned> tables;
    ps2::gs::swizzle_tables(tables);
    std::array<unsigned,512> clut{};
    std::array<WGPUBindGroupLayoutEntry,8> entries;
    for (unsigned i=0;i<entries.size();++i) {
        auto &e=entries[i]; e=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e.binding=i; e.visibility=WGPUShaderStage_Compute;
        e.buffer.type=i==2 ? WGPUBufferBindingType_Uniform : (i==1 || i==3 || i==6) ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
        e.buffer.hasDynamicOffset=i==2;
        if (i==2) e.buffer.minBindingSize=sizeof(ScenePartyParam);
    }
    auto desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    desc.entries=entries.data(); desc.entryCount=entries.size();
    Context ctx{gpu.device,gpu.queue,gpu.upload(ps2::gs::g_memory,sizeof ps2::gs::g_memory),
        gpu.upload(tables.data(),tables.size()*4),gpu.upload(clut.data(),sizeof clut),
        wgpuDeviceCreateBindGroupLayout(gpu.device,&desc),1,kFixtureGsShader};
    check(scene_init(ctx),"production PC scene init");
    const auto arena=gpu.upload(image.data(),image.size()*4);
    const auto uniform=gpu.buffer(sizeof(ScenePartyParam),WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    const auto scratch=gpu.buffer(256,WGPUBufferUsage_Storage);
    const auto cache=gpu.buffer(256,WGPUBufferUsage_Storage);
    const auto decoded=gpu.buffer(256,WGPUBufferUsage_Storage);
    std::array<WGPUBindGroupEntry,8> bindings;
    const WGPUBuffer buffers[]{ctx.vram,ctx.tables,uniform,arena,ctx.clut,scratch,cache,decoded};
    for (unsigned i=0;i<bindings.size();++i) {
        auto &b=bindings[i]; b=WGPU_BIND_GROUP_ENTRY_INIT; b.binding=i; b.buffer=buffers[i];
        b.size=i==2 ? sizeof(ScenePartyParam) : WGPU_WHOLE_SIZE;
    }
    auto gd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout=ctx.layout; gd.entries=bindings.data(); gd.entryCount=bindings.size();
    const auto scene_data=wgpuDeviceCreateBindGroup(gpu.device,&gd);
    check(scene_data,"typed canvas compute binding");

    namespace hud = at1::ui_coordinates::source;
    using at1::ui_coordinates::Edge;
    hud::Rect bounds{65535,65535,-65535,-65535};
    for (const auto &d : commands) {
        const auto &[x,y,x2,y2,u,v,u2,v2]=d.xyuv;
        bounds.left=std::min(bounds.left,x); bounds.right=std::max(bounds.right,x2);
        bounds.top=std::min(bounds.top,y); bounds.bottom=std::max(bounds.bottom,y2);
    }
    // Inverse of the scene's existing centre projection at x=[0,640].
    // The test inset chooses an exactly integer physical displacement at
    // 1280 wide, so the original whole-image readback is a simple oracle.
    constexpr int wide_edge=(640-80)*16*4/3;
    constexpr hud::Rect wide_aperture{-80*16*4/3,0,wide_edge,448*16};
    constexpr auto margin=wide_edge-735*16;
    const auto plan=hud::dock_group(bounds,wide_aperture,hud::AxisDock{Edge::end,margin});
    const auto classic=hud::dock_group(bounds,{0,0,640*16,448*16},{});
    check(plan && plan->dx16>0 && classic && !classic->dx16 && !classic->dy16,"group fits aperture; classic is identity");
    check(!hud::dock_group(bounds,{0,0,1,448*16},hud::AxisDock{Edge::end,0}),"reject undersized aperture");
    constexpr at1::ui_coordinates::DisplayMetrics display{1280,720,1280,720,1};
    at1::window_ui::publish_display(display);
    at1::hud_packets::enabled=true;
    for (unsigned mode=0;mode<16;++mode) {
        const bool wide=mode!=3 && mode!=4;
        const bool typed=mode>=8;
        const bool ticketed=mode==1 || (mode>=4 && mode!=8);
        const ScenePartyTicket ticket{mode+1,mode+1,at1::hud_packets::epoch.load(),display};
        const auto &t=ticket;
        const at1::hud_packets::ScenePartyTicket issued{t.invocation,t.frame,t.epoch,t.display};
        if (ticketed) check(at1::hud_packets::begin_party(issued),"duplicate test roster");
        const unsigned width=1280,height=wide?720:960,pitch=width*4;
        scene_extent(width,height,640,448,wide);
        State st{};
        st.colclamp=1;
        auto &c=st.ctx[0];
        c.frame=0x10a0000;
        c.zbuf=0x10a000118ull;
        c.scissor=639ull<<16 | 447ull<<48;
        std::array<unsigned,120> setups{};
        make_setup(st,6,setups.data());
        c.tex0=tex0; c.alpha=0x8000000044ull; c.test=0x30000;
        make_setup(st,0x156,setups.data()+40);
        c.alpha=0x8000000048ull;
        make_setup(st,0x46,setups.data()+80);
        std::vector<unsigned> prim(28*(commands.size()+1));
        const auto bits=[](float f){return std::bit_cast<unsigned>(f);};
        prim[1]=1; prim[6]=bits(640); prim[7]=bits(448); prim[13]=0x00423925;
        auto draw=[&,i=1u](const Draw &d) mutable {
            const bool bar=d.attr==0x46;
            auto *r=prim.data()+28*i++;
            r[0]=bar?2:1; r[1]=1; r[13]=d.rgba; r[20]=bits(1);
            auto [x,y,x2,y2,u,v,u2,v2]=d.xyuv;
            // Control mode 2 draws additive bars too early, leaving their
            // original data and geometry intact to isolate ordering.
            const float dx=(mode==2 ? plan->dx16 : 0)/16.f;
            r[4]=bits(x/16.f+dx); r[5]=bits(y/16.f);
            r[6]=bits((x2-x)/16.f); r[7]=bits((y2-y)/16.f);
            r[15]=bits(float(u)); r[16]=bits(float(v)); r[18]=bits(float(u2)); r[19]=bits(float(v2));
        };
        if (mode==2) for (const auto &d:commands) if (d.attr==0x46) draw(d);
        for (const auto &d:commands) if (mode!=2 || d.attr!=0x46) draw(d);
        SceneBatch batch{};
        batch.prims=prim.data(); batch.prim_count=unsigned(prim.size()/28);
        batch.setups=setups.data(); batch.setup_count=3;
        batch.fbw=10; batch.fpsm=1; batch.maxx=639; batch.maxy=447;
        std::vector<ScenePartySprite> sideband;
        if (ticketed) {
            const unsigned burst=commands.size()==89 ? 9 : 8;
            for (unsigned i=0;i<commands.size();++i)
                if (!(mode==5 && i==commands.size()-1)) sideband.push_back({i+1,{ticket,i,i>=burst}});
            batch.party=sideband;
            batch.party_ordinals_valid=mode!=6;
        }
        const auto before=prim;
        ScenePartyParam param{};
        if (!typed) scene_batch(batch,false,atlas_words,image);
        else {
            // Replace one actual HP pair at its original command boundary,
            // with prefix and suffix batches coming from different flushes.
            const auto prefix=num_begin+1;
            auto first=batch; first.prim_count=prefix;
            std::vector<ScenePartySprite> head,tail;
            if (ticketed) {
                for (auto s:sideband) {
                    if (s.primitive<prefix) head.push_back(s);
                    else if (s.primitive>=num_end+1) {
                        s.primitive-=num_end+1;
                        s.part.ordinal-=num_end-num_begin-1;
                        tail.push_back(s);
                    }
                }
            }
            first.party=head;
            scene_batch(first,false,atlas_words,image);
            if (mode==11) scene_prepare(arena); // late roster must not reactivate after prepare
            scene_position(1);
            const native_ui_bridge::Target target{0,10,0,0,639,447,1};
            const at1::hud_packets::PartyCanvas part{issued,num_begin,true};
            const at1::hud_packets::PartyCanvasScope scope(ticketed?&part:nullptr);
            const auto ink=scene_canvas(target,canvas,0);
            check(ink.width && ink.height,"production typed Canvas did not record");
            param={0,10,unsigned(canvas.x),unsigned(canvas.y),canvas.width,canvas.height,ink_offset,
                0,639,0,447,1,1,0,canvas.width,unsigned(canvas.x),0,ink.logical_w,ink.logical_h,
                ink.x,ink.y,ink.width,ink.height,1,0,ink.source_x,ink.source_y,1};
            scene_position(2);
            auto last=batch; last.prims+=28*(num_end+1); last.prim_count-=num_end+1; last.party=tail;
            scene_batch(last,false,atlas_words,image);
        }
        check(before==prim,"consumer changed original draw words");
        if(mode>=14) {
            // Open another color bank before scanout selects the one that
            // owns the typed ink and original sprite tape, as in ELMA-II.
            scene_position(3);
            auto other=batch;
            c.frame=0x10a008c;
            std::array<unsigned,40> clear{};
            make_setup(st,6,clear.data());
            other.fbp=0x1180; other.prim_count=1;
            other.setups=clear.data(); other.setup_count=1; other.party={};
            scene_batch(other,false,~0u,{});
        }
        if (ticketed && mode!=7) at1::hud_packets::publish_party(issued,unsigned(commands.size())-(typed?num_end-num_begin-1:0));
        scene_party_finish_source(issued.frame,wide);
        const auto picture=scene_picture({0,10,1,0,0,640,448,0,false,false,mode+(mode==15?2:1)},true,true);
        check(picture.width==width && picture.height==height,picture.reason);
        if(mode>=14) check(std::string_view(picture.reason)=="bank handoff","test must select the retained bank");
        const auto readback=gpu.buffer(std::size_t(pitch)*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        scene_seal(readback,pitch);
        if (mode==12) scene_extent(1024,768,640,448,false); // switch applies to next source, not the queued wide seal
        if (mode==13) at1::hud_packets::reset(); // cancellation must win even after the exact seal
        auto old=param;
        if (mode==10) ++param[25]; // late-invalid uniform claims the wrong original X
        scene_prepare(arena,nullptr,{&param,1});
        if (mode==10) { check(param[25]==old[25]+1,"late refusal edited scene parameters"); param=old; }
        if (typed) {
            unsigned edits=0;
            for (unsigned i=0;i<param.size();++i) if (param[i]!=old[i]) {
                check((mode==9 || mode==12 || mode==14) && (i==19 || i==21 || i==25),"canonical numeric parameter changed");
                ++edits;
            }
            const bool moved=mode==9 || mode==12 || mode==14;
            check(moved ? edits>=2 : !edits,"atomic placement must include the Canvas coordinates");
            wgpuQueueWriteBuffer(gpu.queue,uniform,0,param.data(),sizeof(param));
        }
        const auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,~0u,nullptr,scene_data),"pending compute pass");
        const auto encoded=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&encoded);
        gpu.save(readback,std::size_t(pitch)*height,out+'/'+std::to_string(mode)+".rgba");
        scene_submitted();
        wgpuCommandBufferRelease(encoded); wgpuCommandEncoderRelease(enc); wgpuBufferRelease(readback);
        scene_position(0);
    }
    check(!gpu.errors,"uncaptured Vulkan validation error");
    return 0;
}
}
}

int main(int argc,char **argv) try {
    return argc==4?ps2::gs::gpu::hw::battle_hud(argv[1],argv[2],argv[3]):1;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 2; }
