// Exercise the native recorder through the existing offscreen owner.
#define main source_over_main
#include "../../pc_scene_source_over_wgpu.cpp"
#undef main
#include "at1_q38_source.hpp"
#include "at1_hd_textures.hpp"
namespace ps2::gs::gpu::hw {
namespace {
using namespace live;
#include "fringe_batch_inputs.inc"
struct Sprite { std::uint64_t tex; unsigned xyuv[8], z, rgba, fog; };
constexpr auto tex = 0x2000000622410400ull | (0x3000ull << 37);
constexpr Sprite source[] = {
    {tex, {25600,32000,27200,35200,2560,0,3584,2048}, 1256, 0x80808080u, 255},
    {tex & ~0x3fffull, {26656,32864,27968,33344,2560,0,3584,2048}, 1256, 0x80808080u, 255},
};
constexpr unsigned W=1280,H=720,S=1, bank=0x1180,zbank=0x2300;
std::vector<unsigned> map(Device &d,WGPUBuffer b,std::size_t n) {
    auto status=WGPUMapAsyncStatus_Aborted;auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents;cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*){*static_cast<WGPUMapAsyncStatus*>(p)=s;};
    wgpuBufferMapAsync(b,WGPUMapMode_Read,0,n,cb);wgpuDevicePoll(d.device,true,nullptr);wgpuInstanceProcessEvents(d.instance);
    check(status==WGPUMapAsyncStatus_Success,"offscreen map");
    const auto *r=static_cast<const unsigned*>(wgpuBufferGetConstMappedRange(b,0,n));check(r,"mapped contents");
    std::vector<unsigned> out(r,r+n/4);wgpuBufferUnmap(b);return out;
}
void in_record(unsigned *r,const Sprite &o) {
    auto b=[](float v){return std::bit_cast<unsigned>(v);};const auto *p=o.xyuv;
    r[1]=1;r[4]=b((int(p[0])-27648)/16.f);r[5]=b((int(p[1])-29184)/16.f);
    r[6]=b((int(p[2])-int(p[0]))/16.f);r[7]=b((int(p[3])-int(p[1]))/16.f);
    r[11]=o.fog<<8;r[13]=o.rgba;r[15]=b(float(p[4]));r[16]=b(float(p[5]));r[18]=b(float(p[6]));r[19]=b(float(p[7]));r[20]=b(1);r[24]=o.z;
}
unsigned cbp(std::uint64_t tex){return unsigned(tex>>37)&0x3fffu;}
std::size_t physical(unsigned bp,unsigned bw,unsigned x,unsigned y){return std::size_t(ps2::gs::address32(bp,bw,x,y))/4*S;}
struct Result {std::vector<unsigned> rgba;bool admitted{},selected{};};
int fringe_run(){
    Device gpu;ps2::gs::build_tables();std::vector<unsigned> tables;ps2::gs::swizzle_tables(tables);
    g_swizzle=tables;
    g_hd.enable_original_tracking(true);
    std::vector<unsigned> initial(ps2::gs::kMemorySize/4*S,0xa16b245au);
    for(unsigned y=0;y<256;++y)for(unsigned x=139;x<256;++x){
        for (auto bp : {0u, unsigned(tex)&0x3fffu}) {
            auto dst=physical(bp,4,x,y);
            initial[dst]=(initial[dst]&0xf0ffffffu)|(((x+y)%15+1)<<24);
        }
    }
    std::array<unsigned,512> clut{};
    for(unsigned k=0;k<16;++k) {
        clut[k]=0x803f4700u + k;
        initial[physical(cbp(source[0].tex),1,k&7u,k>>3)] = 0x4000449au + (k<<16);
    }
    const auto vr=gpu.buffer(initial.size()*4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    const auto cm=gpu.buffer(sizeof clut,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(gpu.queue,vr,0,initial.data(),initial.size()*4);wgpuQueueWriteBuffer(gpu.queue,cm,0,clut.data(),sizeof clut);
    std::array<WGPUBindGroupLayoutEntry,8> entries;
    for(unsigned i=0;i<8;++i){auto &e=entries[i];e=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;e.binding=i;e.visibility=WGPUShaderStage_Compute;e.buffer.type=i==2?WGPUBufferBindingType_Uniform:(i==1||i==3||i==6)?WGPUBufferBindingType_ReadOnlyStorage:WGPUBufferBindingType_Storage;}
    auto bd=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;bd.entryCount=8;bd.entries=entries.data();
    Context ctx{gpu.device,gpu.queue,vr,gpu.upload(tables.data(),tables.size()*4),cm,wgpuDeviceCreateBindGroupLayout(gpu.device,&bd),S,kFixtureGsShader};
    check(scene_init(ctx),"production native renderer init");
    unsigned old[16],tint[16],alpha0[16];
    for(unsigned k=0;k<16;++k){old[k]=initial[physical(cbp(source[0].tex),1,k&7u,k>>3)];tint[k]=(old[k]&0xff000000u)|0x0066ed2fu;alpha0[k]=tint[k]&0xffffffu;}
    auto colors=[&](const unsigned *v){auto r=gpu.buffer(64,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);wgpuQueueWriteBuffer(gpu.queue,r,0,v,64);return r;};
    const auto old_src=colors(old),tint_src=colors(tint),alpha_src=colors(alpha0);
    const auto nibble_word=physical(unsigned(tex)&0x3fffu,4,160,32);
    const unsigned lane_data[]={initial[nibble_word],initial[nibble_word]^0x05000000u,initial[nibble_word]^0xf0000000u};
    const auto lane_src=gpu.buffer(sizeof lane_data,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    wgpuQueueWriteBuffer(gpu.queue,lane_src,0,lane_data,sizeof lane_data);
    enum Mode {Baseline,Direct,TooEarly,ShallowDepth,Identity,Partial,Reset,Loading,Drift,Classic,
               ClassicBaseline,Alias,Prepared,WrongFormat,WrongBank,AlphaBound,Mipmapped,LostTarget,
               ChangedCount,ChangedShape,ChangedSetup,UnmappedPlan,Duplicate,ColdPipeline,
               Live,LiveClassic,EarlyPalette,EarlyNibble,OtherNibble,LateSamePalette,LateOtherNibble,
               ImagePalette,ImageOther,PrefixColor,PrefixDepth,ShadowReset,SourceReset,RendererReset,
               Opening,OpeningSecondClear,NoClear,LateClear,OpeningReset,OpeningSerial,OpeningWrongBank,
               OpeningWrongDepth,OpeningPublished,OpeningAlreadyOpened};
    auto run_case=[&](Mode mode,unsigned delta=0,bool disable_marker=false){
        const bool opening=mode>=Opening;
        scene_reset();bool wide=mode!=Classic&&mode!=ClassicBaseline&&mode!=LiveClassic;const auto width=wide?W:960u;scene_extent(width,H,640,448,wide);
        State st{};st.prim=0x176;st.prmodecont=1;st.colclamp=1;st.texa=0x8000008080ull;
        auto &c=st.ctx[0];c.frame=0x10a008c;c.zbuf=0xa000118;c.scissor=0x1bf0000027f0000ull;c.test=0x30000;c.xyoffset=0x720000006c00ull;
        auto words=[&](const State &a,unsigned attr){std::array<unsigned,40> r{};make_setup(a,attr,r.data());return r;};
        auto batch=[&](const unsigned *s,const unsigned *r,unsigned command){SceneBatch b{};b.prims=r;b.prim_count=1;b.setups=s;b.setup_count=1;b.fbp=bank;b.fbw=10;b.fpsm=1;b.zbp=zbank;b.zpsm=0x3a;b.zte=b.zwrite=true;b.maxx=639;b.maxy=447;scene_position(command);scene_batch(b,false);check(SC.valid,SC.reason);};
        auto bg=words(st,6);std::array<unsigned,28> clear{};clear[1]=1;clear[6]=std::bit_cast<unsigned>(640.f);clear[7]=std::bit_cast<unsigned>(448.f);clear[13]=0x88664526u;
        clear[3]=639u|(447u<<16);
        batch(bg.data(),clear.data(),0);
        const auto previous_gen=SC.gen->id;
        if(opening){
            scene_reset(); // ordinary boundary: the old handles still exist, but do not own a valid picture
            scene_position(3); // LV.at is stale from the previous recording; the retained op precedes it
            check(!SC.valid && SC.gen && SC.widescreen && !LV.fringe_prepared && !LV.cursor && !SC.selection &&
                LV.at==3 && LV.ops.back().after==0,"Windows pre-CLD renderer state");
        }
        FringeMaterial material{19,93,source[0].tex,0x60,128,true};
        if(mode==Alias) material.tex0=(material.tex0 & ~(0x3fffull<<37)) | (std::uint64_t(zbank)<<37);
        if(mode==AlphaBound)material.alpha_max=129;
        if(mode==Mipmapped)material.tex1|=4u;
        if(!opening)scene_position(1);
        auto position=scene_fringe_position(material);
        if(mode==WrongBank)position.target[0] ^= 0x1180u;
        if(mode==Reset){scene_reset();scene_extent(width,H,640,448,wide);batch(bg.data(),clear.data(),0);}
        auto check_now=material;
        if(mode==Identity)check_now.owner++;
        if(mode==Loading)check_now.ready=false;
        if(mode==Drift)check_now.revision++;
        c.test=0x5140b;c.clamp=5;c.alpha=0x8000000044ull;c.tex1=0x60;c.tex0=source[0].tex;
        if(mode==ColdPipeline)c.test=0x7140b; // optional GREATER key, ordinary shapes use GEQUAL
        auto ls=words(st,0x176);if(mode==Partial)ls[10]|=1u;
        if(mode==WrongFormat)ls[25]+=256;
        std::array<unsigned,28> lower{};in_record(lower.data(),source[0]);
        const FringeCandidate staged{position,check_now,ls,lower};
        c.test=0x5140b;
        c.tex0=source[1].tex;
        auto us=words(st,0x176);
        c.test=0x50000; // GEQUAL, write depth; opaque solids
        auto solid=words(st,6);
        auto &open=g_batch;
        open={};g_pre.clear();g_image={};g_commands=opening?std::vector<unsigned>{}:std::vector<unsigned>{1};
        open.setups.insert(open.setups.end(),solid.begin(),solid.end());
        open.setups.insert(open.setups.end(),us.begin(),us.end());
        if(opening)open.setups.insert(open.setups.end(),bg.begin(),bg.end());
        const FringeCandidate *claim=mode==Baseline||mode==ClassicBaseline ? nullptr : &staged;
        const auto paint = [&](float x,float y,float w,float h,unsigned z,unsigned rgba,const FringeCandidate *mark) {
            const auto b=[](float v){return std::bit_cast<unsigned>(v);};
            unsigned r[28]{}; r[1]=1;r[4]=b(x);r[5]=b(y);r[6]=b(w);r[7]=b(h);r[13]=rgba;r[24]=z;
            r[2]=unsigned(y)<<16;r[3]=(unsigned(y+h-1)<<16)|19u;
            append_batch_shape(open,r,mark);
        };
        const auto add_clear=[&]{auto r=clear;r[0]=2;open.prims.append(r.data(),r.size());};
        if(opening && mode!=OpeningSecondClear && mode!=NoClear && mode!=LateClear) add_clear();
        else paint(-100,200,120,155,500,0x802a44c9u,mode==TooEarly?claim:nullptr);
        if(mode==OpeningSecondClear) add_clear();
        else paint(-52,310,72,30,mode==ShallowDepth?1000:1700,0x80dfc221u,mode==Duplicate?claim:nullptr);
        unsigned upper[28]{}; in_record(upper,source[1]);upper[0]=1;
        if(opening)upper[1]=0x101u; // exact original sprite word in Windows draw at-append
        if(mode<Live) append_batch_shape(open,upper,mode==TooEarly?nullptr:claim);
        else {
            c.test=0x5140b; // current state at the original neighbour's kick
            // Shadow and GPU start with identical known 4HL bytes and their
            // own CT32 palette, not the canonical upper CLUT.
            const auto tbp=unsigned(tex)&0x3fffu, pal=cbp(tex);
            const auto seed=[&]{
                const unsigned idx[11]={tbp,4,0x24,0,0,256,0,256*256,0,0,4};
                std::vector<std::uint8_t> bytes(256*256/2);
                for(unsigned i=0;i<256*256;++i) bytes[i/2]|=((initial[physical(tbp,4,i%256,i/256)]>>24)&15u)<<(4*(i%2));
                g_hd.upload(idx,bytes);
                const unsigned colors[11]={pal,1,0,0,0,8,0,16,0,0,32};
                g_hd.upload(colors,{reinterpret_cast<const std::uint8_t *>(delta==1?tint:old),64});
            };
            g_hd.reset();seed();
            const auto pending=[&](unsigned bp,unsigned psm,unsigned bw,unsigned x,unsigned y){
                PreOp op{};op.rect_unaliased=true;op.rec[0]=bp;op.rec[1]=bw;op.rec[2]=psm;
                op.x0=op.x1=x;op.y0=op.y1=y;op.range=pages(bp,bw,psm,x,y,x,y);
                queue_pre(op);
            };
            if(mode==EarlyPalette)pending(pal,0,1,0,0);
            if(mode==EarlyNibble||mode==OtherNibble)pending(tbp,mode==EarlyNibble?0x24:0x2c,4,160,32);
            if(mode==ImagePalette||mode==ImageOther) {
                g_image.active=true;g_image.dbp=mode==ImagePalette?pal:0x3e00;g_image.dbw=1;
                g_image.rrw=8;g_image.total=16;g_image.pending={1,2};
            }
            if(mode==PrefixColor){open.setups[1]=pal;open.setups[2]=1;open.prims[2]=open.prims[3]=0;}
            if(mode==PrefixDepth){open.setups[5]=tbp;open.setups[6]=0x30;open.setups[2]=4;open.prims[2]=160u|(32u<<16);open.prims[3]=open.prims[2];}
            q38_source::Receipt r{};r.epoch=q38_source::epoch.load();r.invocation=1;r.ordinal=2;r.tex0=tex;r.pack_rgba.fill(128);
            for(unsigned i=0;i<2;++i){const auto* p=source[0].xyuv+2*i;r.lower[i]={p[0],p[1],1256,p[4],p[5]};}
            const std::uint64_t tag[]={q38_source::tag,q38_source::regs};std::memcpy(r.packet.data(),tag,16);
            std::memcpy(r.packet.data()+32,&c.tex0,8);
            const unsigned rgba[]={128,128,128,128};std::memcpy(r.packet.data()+16,rgba,16);
            Vertex vs[2]{};
            for(unsigned i=0;i<2;++i) {
                const auto* p=source[1].xyuv+2*i;
                const unsigned words[]={p[4],p[5],0,0,p[0],p[1],1256u<<4,255u<<4};
                std::memcpy(r.packet.data()+48+32*i,words,32);
                auto &v=vs[i];v.x=p[0];v.y=p[1];v.u=p[4];v.v=p[5];v.z=1256;v.q=1.f;v.r=v.g=v.b=v.a=128;v.f=255;
            }
            {
                q38_source::KickScope scope(r);
                fringe_before_neighbour_clut(*q38_source::next_kick,c.tex0);
                const bool observed=mode!=LiveClassic&&mode!=EarlyPalette&&mode!=EarlyNibble&&mode!=ImagePalette&&mode!=PrefixColor&&mode!=PrefixDepth;
                if(bool(g_fringe_at_tag)!=observed) std::cerr<<"owner gate mode="<<mode<<" delta="<<delta<<" observed="<<bool(g_fringe_at_tag)<<'\n';
                check(bool(g_fringe_at_tag)==observed,"GPU owner pre-CLD footprint, lane and prefix gate");
                const auto *own=q38_source::neighbour(st,vs,2);check(own==&r,"consume the authentic neighbour shape");
                // The negative prefix isolates writer proof; render the same
                // unmodified ordinary fixture after the original-position refusal.
                if(mode==PrefixColor||mode==PrefixDepth){std::copy(solid.begin(),solid.end(),open.setups.begin());open.prims[2]=200u<<16;open.prims[3]=(354u<<16)|19u;}
                append_fringe_neighbour(open,upper,own,std::exchange(g_fringe_at_tag,{}),st);
                check(bool(open.fringe_proof)==observed,"proof follows only the original append");
            }
            if(mode==LateSamePalette){pending(pal,0,1,0,0);seed();} // identical shadow is not an order proof
            if(mode==LateOtherNibble)pending(tbp,0x2c,4,160,32);
            if(mode==ShadowReset){g_hd.reset();seed();}
            if(mode==SourceReset)q38_source::invalidate();
            if(mode==RendererReset){scene_reset();scene_extent(width,H,640,448,wide);batch(bg.data(),clear.data(),0);scene_position(1);}
            if(mode==LateClear)add_clear();
            if(mode==OpeningReset){scene_reset();check(SC.gen->id==previous_gen,"reset really reuses the retained Gen ID");}
            if(mode==OpeningSerial)++g_serial;
            if(mode==OpeningPublished)scene_prepare(nullptr);
            if(mode==OpeningAlreadyOpened)batch(bg.data(),clear.data(),0);
            const auto prims=unsigned(open.prims.size()/28);
            g_pre.clear(); // ordinary emit_pre already retired these records at flush
            revalidate_batch_fringe(open,prims,open.setups.size(),prims,~0u);
        }
        if(claim) check(open.fringe.scene.neighbour==(mode==TooEarly?0u:mode==Duplicate?1u:2u),"original append ordinal");
        if(mode==ChangedShape)open.prims[2*28+27]^=1; // equal size, no effect in the ordinary sprite shader
        if(mode==ChangedSetup)open.setups[40+21]^=1; // fog colour, original sprite has fog factor 255
        const auto canonical_shapes=open.prims;
        const auto canonical_setups=open.setups;
        const auto prims=unsigned(open.prims.size()/28);
        const auto *marker=planned_batch_fringe(open,mode==ChangedCount?4:prims,open.setups.size(),prims,mode==UnmappedPlan?16u:~0u);
        if(mode==ChangedShape||mode==ChangedSetup||mode==ChangedCount||mode==UnmappedPlan||mode==Duplicate)
            check(!marker,"unproven plan must lose only the marker");
        if(mode==Direct||mode==Live)check(marker && marker->neighbour==2,"verified original neighbour is the third shape");
        if(mode==LostTarget){
            scene_extent(width+1,H,640,448,wide);
            check(!SC.gen,"resize releases the old target");
            scene_extent(width,H,640,448,wide);batch(bg.data(),clear.data(),0);
        }
        if(mode==Prepared)scene_prepare(nullptr);
        scene_position(1);
        SceneBatch b{};b.prims=open.prims.data();b.prim_count=prims;b.setups=open.setups.data();b.setup_count=unsigned(open.setups.size()/40);
        b.fbp=bank;b.fbw=10;b.fpsm=1;b.zbp=zbank;b.zpsm=0x3a;b.zte=b.zwrite=true;
        b.minx=0;b.miny=200;b.maxx=20;b.maxy=354;b.fringe=disable_marker?nullptr:marker;
        if(opening){b.miny=0;b.maxx=639;b.maxy=447;}
        // These inject drift only into the optional evidence, not the ordinary batch.
        if(mode==OpeningWrongBank)open.fringe.scene.candidate.position.target[0]^=0x20u;
        if(mode==OpeningWrongDepth)open.fringe.scene.candidate.setup[5]^=0x20u;
        const auto v0=LV.vertices.size(),o0=LV.ops.size(),p0=g_gpu.pipelines.size();
        scene_batch(b,false);
        check(SC.valid==(mode!=NoClear),SC.reason);
        const auto vanilla_vertices=mode==NoClear?0u:mode==LateClear?6u:mode==OpeningSecondClear?12u:18u;
        const bool admitted=LV.vertices.size()==v0+vanilla_vertices+6;
        check(LV.vertices.size()==v0+vanilla_vertices+(admitted?6:0) && LV.ops.size()==o0+(mode!=NoClear),"same ordinary vertices and draw count at the original raster command");
        if(mode!=NoClear)check(LV.ops.back().after==1 && LV.ops.back().clear==(opening&&mode!=OpeningAlreadyOpened),"same ordinary Draw on the original raster command");
        if(mode==Reset)check(SC.gen->id==position.generation && !admitted,"real reset must revoke reused Gen ID");
        if(mode==ColdPipeline)check(g_gpu.pipelines.size()==p0,"optional cache miss cannot compile, poll or cache a failure");
        if(mode==Direct||mode==Live)check(admitted && LV.vertices[v0].r==0xc9 && LV.vertices[v0+6].r==0x21 &&
            LV.vertices[v0+12].a==128 && LV.vertices[v0+18].a==128 &&
            (LV.setups[(LV.vertices[v0+12].si&0x7fffffffu)*kHwSetup+41]&128) &&
            !(LV.setups[(LV.vertices[v0+18].si&0x7fffffffu)*kHwSetup+41]&128),"earlier0, earlier1, fringe, exact neighbour");
        check(open.prims==canonical_shapes && open.setups==canonical_setups,"native preflight/recording never edits canonical input");
        if(mode==Opening && !disable_marker)check(admitted && SC.gen->id==previous_gen && LV.vertices[v0].r==0x26 && LV.vertices[v0+6].r==0x21 &&
            (LV.setups[(LV.vertices[v0+12].si&0x7fffffffu)*kHwSetup+41]&128) &&
            !(LV.setups[(LV.vertices[v0+18].si&0x7fffffffu)*kHwSetup+41]&128),"retained target: clear, earlier, fringe, original 0x101 neighbour");
        auto pic=scene_picture({bank,10,1,0,0,640,448,0,false,false,1},true,false);
        const unsigned pitch=(width*4+255)&~255u;
        const auto read=gpu.buffer(std::size_t(pitch)*H,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        // For refusal compare the still-unmodified attachment as well; the true
        // runtime has no selected native picture and uses canonical GS instead.
        if(!pic.width)SC.selection=SC.gen.get();
        scene_position(2);scene_seal(read,pitch);scene_prepare(nullptr);
        const auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        auto update=[&](WGPUBuffer v){for(unsigned i=0;i<16;++i)wgpuCommandEncoderCopyBufferToBuffer(enc,v,i*4,vr,physical(cbp(material.tex0),1,i&7u,i>>3)*4,4);};
        auto nibble=[&](unsigned index){wgpuCommandEncoderCopyBufferToBuffer(enc,lane_src,index*4,vr,nibble_word*4,4);};
        const unsigned queued_lane=mode==EarlyNibble?1:(mode==OtherNibble||mode==LateOtherNibble)?2:0;
        const bool queued_palette=mode==EarlyPalette||mode==ImagePalette||mode==LateSamePalette;
        scene_encode(enc,0,nullptr,nullptr);
        if(delta==1||mode==EarlyPalette||mode==ImagePalette)update(tint_src);
        if(delta==3)update(alpha_src);
        if(mode==LateSamePalette)update(old_src);
        if(queued_lane)nibble(queued_lane);
        scene_encode(enc,1,nullptr,nullptr);
        if(delta==2)update(tint_src);
        scene_encode(enc,~0u,nullptr,nullptr);
        if(delta||queued_palette)update(old_src); // restore fixture writers before measuring shared resources
        if(queued_lane)nibble(0);
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(gpu.queue,1,&cmd);
        auto raw=map(gpu,read,std::size_t(pitch)*H);std::vector<unsigned> out;out.reserve(width*H);
        for(unsigned y=0;y<H;++y)out.insert(out.end(),raw.begin()+std::size_t(y)*pitch/4,raw.begin()+std::size_t(y)*pitch/4+width);
        scene_submitted();wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);wgpuBufferRelease(read);
        return Result{std::move(out),admitted,pic.width!=0};
    };
    const auto base=run_case(Baseline),red=run_case(TooEarly),good=run_case(Direct),early=run_case(Direct,1),late=run_case(Direct,2),alpha=run_case(Direct,3),depth=run_case(ShallowDepth);
    check(base.selected&&red.admitted&&good.admitted&&early.admitted&&late.admitted,"actual PC renderer accepted native-only experiment");
    const auto sample=[](const Result &r,float x,float y){return r.rgba[unsigned(y*H/448)*W+unsigned(W/8+x*W*0.75f/640)];};
    check(sample(base,-75,280)!=sample(good,-75,280) && sample(red,-75,280)!=sample(good,-75,280),"RED/GREEN: earlier0 must load into the fringe's alpha blend");
    check(sample(good,-45,323)==sample(base,-45,323) && sample(good,-45,323)!=sample(depth,-45,323),"earlier1 owns the depth sample");
    check(sample(good,-45,245)==sample(base,-45,245) && sample(good,-45,245)!=sample(good,-45,270),"same-depth neighbour wins using its own latched palette");
    check(late.rgba==good.rgba && early.rgba!=good.rgba,"preceding VRAM write is sampled; following writer cannot overtake draw");
    check(alpha.rgba==base.rgba,"original alpha test rejects all zero alpha");
    unsigned changed=0,delta=0,minx=W,miny=H,maxx=0,maxy=0;
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){const unsigned at=y*W+x;if(good.rgba[at]!=base.rgba[at]){++changed;minx=std::min(minx,x);miny=std::min(miny,y);maxx=std::max(maxx,x);maxy=std::max(maxy,y);}
        if(early.rgba[at]!=base.rgba[at]||good.rgba[at]!=base.rgba[at])check(8*x<W,"native scalar image changed outside left fringe");
        if(early.rgba[at]!=good.rgba[at])++delta;
    }
    check(changed>0&&delta>0,"visible lower fringe");
    for(auto m:{Identity,Partial,Reset,Loading,Drift,Alias,Prepared,WrongFormat,WrongBank,AlphaBound,Mipmapped,LostTarget,
                ChangedCount,ChangedShape,ChangedSetup,UnmappedPlan,Duplicate,ColdPipeline}){
        const auto r=run_case(m);if(r.admitted||r.rgba!=base.rgba)std::cerr<<"mode="<<m<<" admitted="<<r.admitted<<'\n';
        check(!r.admitted&&r.rgba==base.rgba,"refusal changed original composition");
    }
    auto classic=run_case(Classic),classic_base=run_case(ClassicBaseline);check(!classic.admitted&&classic.rgba==classic_base.rgba,"4:3 unchanged");
    const auto live=run_case(Live);
    check(live.admitted && live.rgba==good.rgba && run_case(Live,1).rgba==early.rgba && run_case(Live,2).rgba==good.rgba,
        "own current material matches explicit GPU oracle at the original ordinal");
    for(auto m:{OtherNibble,LateOtherNibble,ImageOther}) {
        const auto r=run_case(m);check(r.admitted&&r.rgba==good.rgba,"unrelated writer does not suppress fringe");
    }
    for(auto m:{EarlyPalette,EarlyNibble,LateSamePalette,ImagePalette,PrefixColor,PrefixDepth,ShadowReset,SourceReset,RendererReset}) {
        const auto r=run_case(m);check(!r.admitted&&r.rgba==base.rgba,"relevant writer/reset must not change ordinary composition");
    }
    const auto live_classic=run_case(LiveClassic);check(!live_classic.admitted&&live_classic.rgba==classic_base.rgba,"GPU owner path keeps 4:3 unchanged");

    for(auto mode:{Opening,OpeningSecondClear}) {
        const auto opening_base=run_case(mode,0,true),opening=run_case(mode);
        unsigned opening_rgb=0;
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
            const auto i=y*W+x;
            if((opening.rgba[i]^opening_base.rgba[i])&0x00ffffffu){++opening_rgb;check(8*x<W,"opening changed RGB outside the left fringe");}
        }
        check(opening_base.selected && !opening_base.admitted && opening.selected && opening.admitted && opening_rgb,
            "RGB witness after ordinary opening of the initially invalid target");
        std::cout<<"PASS invalid-but-retained wide target: ordinary clear at shape "<<unsigned(mode==OpeningSecondClear)
            <<", exact 0x101 neighbour, RGB fringe pixels="<<opening_rgb<<'\n';
    }
    for(auto mode:{NoClear,LateClear,OpeningReset,OpeningSerial,OpeningWrongBank,OpeningWrongDepth,OpeningPublished,OpeningAlreadyOpened}){
        const auto plain=run_case(mode,0,true),denied=run_case(mode);
        check(!denied.admitted && denied.selected==plain.selected && denied.rgba==plain.rgba,"opening refusal must leave ordinary composition unchanged");
    }
    std::cout<<"PASS no/late clear, reused Gen after reset, serial drift, stale color/depth, early publish and intervening opening\n";

    auto rvr=gpu.buffer(initial.size()*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead),rcl=gpu.buffer(sizeof clut,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);wgpuCommandEncoderCopyBufferToBuffer(enc,vr,0,rvr,0,initial.size()*4);wgpuCommandEncoderCopyBufferToBuffer(enc,cm,0,rcl,0,sizeof clut);
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(gpu.queue,1,&cmd);
    check(map(gpu,rvr,initial.size()*4)==initial,"canonical scaled VRAM changed");
    auto cl=map(gpu,rcl,sizeof clut);check(std::equal(cl.begin(),cl.end(),clut.begin()),"canonical latched CLUT changed");
    check(!gpu.errors,"WGPU validation");
    std::cout<<"RED wrong ordinal; GREEN [earlier0, earlier1, fringe, neighbour], one draw op before next VRAM writer; fringe="<<changed<<" tinted_delta="<<delta<<" bbox="<<minx<<','<<miny<<':'<<maxx<<','<<maxy<<'\n';
    std::cout<<"PASS RGB/load/depth, alpha, next-writer order, plan/identity/setup drift, reused Gen, lost target, bank, 4:3; canonical GPU VRAM="<<initial.size()*4<<" CLUT="<<sizeof clut<<" unchanged\n";
    std::cout<<"PASS exact Q38 GPU-owner handoff: current CBP, pending palette/4HL and independent 4HH, IMAGE, color/depth prefix, identical late write, shadow/source/renderer reset, 4:3\n";
    return 0;
}
}}
int main()try {return ps2::gs::gpu::hw::fringe_run();}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
