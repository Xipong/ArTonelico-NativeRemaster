// Independent PC material oracle. The source receiver builds every material;
// expected pixels use coverage, attachment depth and ordinary blend equations.
// This fixture deliberately never reads the renderer's integer depth cache.
namespace pc_material_test {
using namespace live;
constexpr unsigned width=64,height=48,background=0x9a493721u;
constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
enum class Blend { replace, over, add, reverse, reverse_over, difference };
struct Layer {
    float x=8,y=4,w=48,h=40,z=100,dx=0;
    unsigned color=0x80684828u;
    Blend blend=Blend::replace;
    unsigned alpha_fail=0,reference=64,compare=2;
    bool alpha_test=false,zwrite=true;
    std::array<unsigned,4> texels{};
    std::uint64_t image{};
    bool linear{};
};
struct Pixels { std::vector<unsigned> color;std::vector<float> depth; };
struct Recipe {
    Layer layer;
    State state;
    scene_source::WorldDraw source;
};

void submit(At1HalEncoder encoder) {
    flush_world_parameters();
    const auto command=at1HalEncoderFinish(encoder,nullptr);
    need(command,"finish PC material frame");
    need(at1HalSubmit(g_queue,1,&command)!=0,"submit PC material frame");
    at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
    hw::scene_submitted();
}
void fence() {
    std::atomic_int done{};
    auto callback=AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    callback.userdata1=&done;
    callback.callback=[](At1HalQueueWorkDoneStatus status,At1HalStringView,void *data) {
        *static_cast<std::atomic_int *>(data)=status==At1HalQueueWorkDoneStatus_Success?1:-1;
    };
    at1HalQueueOnSubmittedWorkDone(g_queue,callback);
    while(!done)at1HalDevicePoll(g_device,true,nullptr);
    need(done==1,"PC material queue completed");
}
void clear(At1HalEncoder encoder,live::Gen &target,unsigned color=background) {
    std::array<At1HalRenderPassColorAttachment,2> colors{
        AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=target.color_view;
    colors[0].clearValue={double(color&255u)/255.,double((color>>8)&255u)/255.,
        double((color>>16)&255u)/255.,double(color>>24)/255.};
    unsigned count=1;
    // Old baselines allocate this derived plane eagerly. Initializing it is
    // input setup, not an oracle or a requirement on the candidate's storage.
    if(target.depth_owner->integer_view)colors[count++].view=target.depth_owner->integer_view;
    for(auto &attachment:std::span(colors).first(count)) {
        attachment.loadOp=At1HalLoadOp_Clear;attachment.storeOp=At1HalStoreOp_Store;
    }
    auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=target.depth_view;depth.depthLoadOp=At1HalLoadOp_Clear;depth.depthStoreOp=At1HalStoreOp_Store;
    depth.depthClearValue=0;
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachments=colors.data();desc.colorAttachmentCount=count;desc.depthStencilAttachment=&depth;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
    need(pass,"clear PC material target");
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    target.depth_owner->native_clear();
}
Pixels read(At1HalEncoder encoder,At1HalTexture color,At1HalTexture depth,unsigned w=width,unsigned h=height) {
    const auto bytes=std::uint64_t(w)*h*4;
    const auto buffer=gpu::make_buffer(2*bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    const std::array textures{color,depth};
    for(unsigned i=0;i<2;++i) {
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
        if(i)from.aspect=At1HalTextureAspect_DepthOnly;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffer;
        to.layout={bytes*i,w*4,h};
        const At1HalExtent3D extent{w,h,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
    }
    submit(encoder);
    std::vector<unsigned> words(w*h*2);
    need(read_replay_buffer(buffer,bytes*2,words.data()),"read PC RGBA and attachment depth");
    at1HalBufferRelease(buffer);
    Pixels pixels;pixels.color.assign(words.begin(),words.begin()+w*h);pixels.depth.resize(w*h);
    for(unsigned i=0;i<w*h;++i)pixels.depth[i]=std::bit_cast<float>(words[w*h+i]);
    return pixels;
}
void initialize(unsigned format,unsigned physical_w=width,unsigned physical_h=height,unsigned depth_format=0x31u) {
    gpu::wait_idle();hw::scene_reset(true);hw::scene_motion_capture(false);
    hw::scene_extent(physical_w,physical_h,width,height);
    auto initial=gpu::state(0,format,width,height);
    initial.ctx[0].zbuf=std::uint64_t(depth_format&15u)<<24; // source-authored depth format
    initialize_fixture_target(initial);
    // Let the surface owner perform its cold initialization before the
    // fixture clears the known background for the measured source recipe.
    hw::scene_prepare();
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    if(const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
        at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
    }
    submit(encoder);
}
void publish(const Layer &layer) {
    if(layer.image)gpu::publish_image({{layer.image,0,0},2,2,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(layer.texels.data()),sizeof layer.texels}});
}
Recipe recipe(Layer layer,unsigned format,unsigned id,unsigned depth_format=0x31u) {
    Recipe result;result.layer=layer;result.state=gpu::state(0,format,width,height);
    auto &source=result.source;
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->count=6;mesh->topology=scene_source::WorldTopology::triangles;
    constexpr std::array<std::array<float,2>,6> corners{{{0,0},{1,0},{0,1},{1,0},{1,1},{0,1}}};
    for(unsigned i=0;i<corners.size();++i) {
        const auto [u,v]=corners[i];auto &vertex=mesh->vertices[i];
        vertex.local={layer.x+u*layer.w,layer.y+v*layer.h,layer.z+u*layer.dx,1};
        vertex.rgba=layer.image?0x80808080u:layer.color;vertex.uv={u,v};
    }
    source.instance=source.resource=id;source.lifetime=0x50434d;source.frame=1;
    source.geometry=std::move(mesh);source.space=scene_source::WorldSpace::world;
    source.source.version=scene_source::qmap_version;source.source.kind=scene_source::qmap_quad;
    auto &camera=source.source.camera;
    camera.identity=7;camera.generation=1;camera.sample=1;camera.view=camera.projection=identity;
    camera.axes={identity[0],identity[1],identity[2]};camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
    source.source.billboard=camera.axes;source.source.anchor={0,0,0,1};
    source.prim=3u|8u|(layer.blend==Blend::replace?0u:64u)|(layer.image?16u:0u);
    result.state.prim=source.prim;
    auto &state=result.state.ctx[0];
    state.zbuf=(std::uint64_t(depth_format&15u)<<24)|(layer.zwrite?0:1ull<<32);
    state.test=(1u<<16)|(std::uint64_t(layer.compare)<<17);
    if(layer.alpha_test)state.test|=1u|(5u<<1)|(layer.reference<<4)|(layer.alpha_fail<<12);
    if(layer.blend==Blend::over)state.alpha=0x44u;
    if(layer.blend==Blend::add)state.alpha=0x48u;
    if(layer.blend==Blend::reverse)state.alpha=0x42u;
    if(layer.blend==Blend::reverse_over)state.alpha=0x01u;
    if(layer.blend==Blend::difference)state.alpha=0x84u;
    if(layer.image) {
        state.tex0=(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        state.clamp=1u|(1u<<2); // clamp; no atlas edge ambiguity
        if(layer.linear)state.tex1=(1u<<5)|(1u<<6); // same linear mag/min, no mips
        source.image_source={layer.image,0,0};publish(layer);
    }
    return result;
}
std::shared_ptr<const live::WorldInstance> queue(Recipe &recipe) {
    gpu::draw_world_geometry(recipe.state,recipe.source);
    need(!live::LV.ops.empty() && live::LV.ops.back().world,"source receiver published a PC World draw");
    return live::LV.ops.back().world;
}
At1HalEncoder encode(bool clear_target=true,unsigned clear_color=background) {
    hw::scene_prepare();
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    if(clear_target)clear(encoder,*SC.gen,clear_color);
    if(const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
        at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
    }
    return encoder;
}
Pixels render(std::vector<Recipe> &recipes) {
    for(auto &item:recipes)queue(item);
    const auto encoder=encode();
    return read(encoder,SC.gen->color,SC.gen->depth);
}
unsigned shade(const Layer &layer,float x,float y) {
    if(!layer.image)return layer.color;
    if(layer.linear) {
        // Independent 2x2 clamp-to-edge bilinear reference in texel centers.
        const auto u=std::clamp((double(x)-layer.x)*2.0/layer.w-.5,0.0,1.0);
        const auto v=std::clamp((double(y)-layer.y)*2.0/layer.h-.5,0.0,1.0);
        unsigned value=0;
        for(unsigned c=0;c<4;++c) {
            const auto channel=[&](unsigned i){return double((layer.texels[i]>>(8*c))&255u);};
            const auto a=std::lerp(channel(0),channel(1),u);
            const auto b=std::lerp(channel(2),channel(3),u);
            value|=unsigned(std::lround(std::lerp(a,b,v)))<<(8*c);
        }
        return value;
    }
    const auto u=std::clamp(unsigned((x-layer.x)*2.f/layer.w),0u,1u);
    const auto v=std::clamp(unsigned((y-layer.y)*2.f/layer.h),0u,1u);
    return layer.texels[v*2+u];
}
unsigned compose(unsigned destination,unsigned source,Blend blend,unsigned format) {
    unsigned result=format==PSMCT24 ? destination&0xff000000u : source&0xff000000u;
    const auto a=double(source>>24)/128.;
    for(unsigned channel=0;channel<3;++channel) {
        const auto s=double((source>>(8*channel))&255u),d=double((destination>>(8*channel))&255u);
        const auto value=blend==Blend::over ? s*a+d*(1-a) : blend==Blend::add ? d+s*a :
            blend==Blend::reverse ? d-s*a : blend==Blend::reverse_over ? s*(1-a)+d*a :
            blend==Blend::difference ? (s-d)*a : s;
        result|=unsigned(std::clamp(std::lround(value),0l,255l))<<(8*channel);
    }
    return result;
}
void oracle(const Pixels &actual,std::span<const Layer> layers,unsigned format,const char *label,
        unsigned tolerance=1,float shift_x=0) {
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        unsigned expected=background;float z=0;const float px=x+.5f-shift_x,py=y+.5f;
        for(const auto &layer:layers) {
            if(px<layer.x || px>=layer.x+layer.w || py<layer.y || py>=layer.y+layer.h)continue;
            const float next=std::floor(layer.z+(px-layer.x)*layer.dx/layer.w)/16777216.f;
            if(layer.compare==0 || (layer.compare==2 && next<z) || (layer.compare==3 && next<=z))continue;
            const auto source=shade(layer,px,py);
            const bool pass=!layer.alpha_test || (source>>24)>=layer.reference;
            if(pass || layer.alpha_fail==1)expected=compose(expected,source,layer.blend,format);
            else if(layer.alpha_fail==3) {
                // RGB_ONLY changes color without modifying stored alpha or Z.
                expected=(expected&0xff000000u)|(compose(expected,source,layer.blend,format)&0xffffffu);
            }
            if(layer.zwrite && (pass || layer.alpha_fail==2))z=next;
        }
        const auto at=y*width+x;
        bool correct=true;
        for(unsigned channel=0;channel<4;++channel) {
            const auto a=int((actual.color[at]>>(8*channel))&255u),b=int((expected>>(8*channel))&255u);
            correct &= unsigned(std::abs(a-b))<=(channel==3?0:tolerance);
        }
        // One source depth code covers interpolation's floating roundoff;
        // ties and layer visibility are still checked by the color oracle.
        correct &= std::abs(actual.depth[at]-z)<=1.f/16777216.f;
        if(!correct) {
            std::cerr<<label<<" pixel "<<x<<','<<y<<" got="<<std::hex<<actual.color[at]
                <<" expected="<<expected<<std::dec<<" depth="<<actual.depth[at]<<" expected="<<z<<'\n';
            throw std::runtime_error("PC material differs from independent attachment oracle");
        }
    }
}
void run(const std::vector<Layer> &layers,unsigned format,const char *label,unsigned tolerance=1) {
    initialize(format);std::vector<Recipe> recipes;
    for(unsigned i=0;i<layers.size();++i)recipes.push_back(recipe(layers[i],format,i+1));
    oracle(render(recipes),layers,format,label,tolerance);
}

void zb_only_pixels() {
    constexpr unsigned plane=width*height;
    constexpr unsigned blended=0x9a2e3759u; // half weight on R/B, retain masked G and physical alpha
    constexpr unsigned z=240,high_raw=0xfedcba98u;
    constexpr float saturated=float(0xffffffu)/16777216.f;
    enum class Mode { fused, split, manual };
    std::vector<unsigned> fused_color;
    for (const auto mode:{Mode::fused,Mode::split,Mode::manual}) {
        const unsigned color_format=mode==Mode::split ? PSMCT32 : PSMCT24;
        const bool manual=mode==Mode::manual;
        const unsigned depth_format=manual ? 0x30u : 0x31u;
        initialize(color_format,width,height,depth_format);
        Layer layer;
        layer.x=8;layer.y=8;layer.w=16;layer.h=16;layer.z=float(z);
        layer.blend=Blend::over;layer.compare=3;
        layer.alpha_test=true;layer.alpha_fail=2;layer.reference=64;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5a01ull;
        layer.texels={0x20937b99u,0x40135f91u,0x20937b99u,0x40135f91u};
        auto gated=recipe(layer,color_format,0x5a01,depth_format);
        // CT32 with all alpha bits masked produces the same planes through
        // the two coverage gates. Keep G masked in both color formats.
        gated.state.ctx[0].frame|=(mode==Mode::split ? 0xff00ff00ull : 0x0000ff00ull)<<32;
        queue(gated);
        auto tied=layer;tied.image=0;tied.alpha_test=false;tied.blend=Blend::replace;
        tied.color=0x80898281u;
        auto strict=recipe(tied,color_format,0x5a02,depth_format);
        queue(strict);

        const auto traced=std::exchange(tail_trace::source_frame,91u+unsigned(mode));
        hw::scene_prepare();
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        auto &target=*SC.gen;
        if (manual) {
            std::array<unsigned,plane> color,integer{},floating{};
            color.fill(background);
            for (unsigned y=0;y<height;++y) {
                integer[y*width+10]=high_raw;
                floating[y*width+10]=std::bit_cast<unsigned>(saturated);
            }
            surface_resampler.restore(g_device,g_queue,encoder,
                {target.color_view,target.depth_owner->integer_view,target.depth_view},width,height,color,integer,floating);
            target.depth_owner->native_clear();
            target.depth_owner->z16_range=target.depth_owner->z24_range=false;
        } else clear(encoder,target);
        if (const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
            at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
        }
        scene_export_depth(encoder,SC.gen->color_resource);
        tail_trace::source_frame=traced;
        const auto raw_buffer=gpu::make_buffer(plane*4,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        auto source=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;source.texture=SC.gen->depth_owner->integer;
        auto destination=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=raw_buffer;destination.layout={0,width*4,height};
        const At1HalExtent3D extent{width,height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&source,&destination,&extent);
        const auto pixels=read(encoder,SC.gen->color,SC.gen->depth);
        if (mode==Mode::fused) fused_color=pixels.color;
        if (mode==Mode::split) need(pixels.color==fused_color,"fused CT24 matches the split hardware blend bit-for-bit");
        std::array<unsigned,plane> raw{};
        need(read_replay_buffer(raw_buffer,sizeof raw,raw.data()),"read exact CT24 ZB_ONLY depth");
        at1HalBufferRelease(raw_buffer);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto i=y*width+x;
            const bool occluded=manual && x==10;
            const bool inside=!occluded && 8<=x && x<24 && 8<=y && y<24;
            const bool accepted=inside && x>=16;
            const unsigned color=accepted ? blended : background;
            const auto actual=pixels.color[i];
            // Hardware source-over can round the contributed R/B by one
            // byte value. Failed coverage and masked lanes must be exact.
            const bool rgb=accepted ?
                (actual&0xff00ff00u)==(color&0xff00ff00u) &&
                std::abs(int(actual&255u)-int(color&255u))<=1 &&
                std::abs(int((actual>>16)&255u)-int((color>>16)&255u))<=1 : actual==color;
            const auto integer=occluded ? high_raw : inside ? z : 0u;
            const float depth=occluded ? saturated : inside ? float(z)/16777216.f : 0.f;
            if (!rgb || pixels.depth[i]!=depth || raw[i]!=integer) {
                std::cerr<<"CT24 ZB_ONLY depth format="<<std::hex<<depth_format<<std::dec<<" pixel="<<x<<','<<y
                    <<std::hex<<" RGBA="<<actual<<"/"<<color<<" raw="<<raw[i]<<"/"<<integer
                    <<std::dec<<" D32="<<pixels.depth[i]<<"/"<<depth<<'\n';
                throw std::runtime_error("CT24 ZB_ONLY changed masked RGB, alpha, or one of its depth planes");
            }
        }
    }
    std::puts("PASS CT24 ZB_ONLY exact RGB/alpha masks, rejected depth, strict ties and raw Z32.");
}

#ifndef AT1_NATIVE_PC_ONLY
// Read the actual GPU argument/count buffer after the production encoder.
// No CPU-generated expected argument buffer is ever fed into the draw.
void indirect_pixels(bool counted) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"indirect firstInstance capability required by this fixture");
    g_gpu.world_indirect_count=counted;
    Layer layer;layer.x=4;layer.y=4;layer.w=24;layer.h=24;layer.z=100;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5101ull;
    layer.texels.fill(0x40735129u);layer.blend=Blend::over;
    auto other=layer;
    other.image=layer.image+1;other.texels.fill(0x804060b0u);
    auto first=recipe(layer,PSMCT24,0x5101);
    first.source.model=identity;
    std::array<Recipe,5> items{first,first,first,first,recipe(other,PSMCT24,0x5105)};
    items.back().source.geometry=first.source.geometry;
    items.back().source.resource=first.source.resource;
    items.back().source.model=first.source.model;
    constexpr std::array<float,5> shifts{0,2000,12,4,36};
    constexpr std::array<float,5> depths{0,0,-20,50,73};
    std::array<Layer,5> expected{};
    for(unsigned i=0;i<items.size();++i) {
        auto &item=items[i];
        item.source.instance=0x5101+i;
        item.source.model[3][0]=shifts[i];item.source.model[3][2]=depths[i];
        expected[i]=item.layer;expected[i].x+=shifts[i];expected[i].z+=depths[i];
        queue(item);
    }
    world_indirect_calls=world_indirect_capacity=0;
    measure_world=true;
    const auto encoder=encode();
    measure_world=false;
    need(world_indirect_calls==2 && world_indirect_capacity==5,
         "same-texture World nodes share a bucket and the other image starts a second bucket");
    const auto output=gpu::make_buffer(world_indirect_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    at1HalEncoderCopyBufferToBuffer(encoder,g_gpu.world_indirect_commands,0,output,0,world_indirect_bytes);
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,PSMCT24,"indirect textured instance coverage",3);
    std::array<std::uint32_t,world_indirect_limit*8> words{};
    need(read_replay_buffer(output,sizeof words,words.data()),"read GPU generated draw list");
    at1HalBufferRelease(output);
    need(words[world_indirect_limit*4]==3 && words[(world_indirect_limit+1)*4]==1,
         "GPU count excludes the offscreen instance and preserves the second bucket");
    constexpr std::array<unsigned,3> visible{0,2,3};
    for(unsigned i=0;i<visible.size();++i)
        need(words[i*4]==6 && words[i*4+1]==1 && words[i*4+2]==0 && words[i*4+3]==visible[i],
             "GPU compacts arguments in original order with correct firstInstance");
    need(words[12]==0 && words[13]==0 && words[14]==0 && words[15]==0,
         "unused indirect records are cleared");
    need(words[16]==6 && words[17]==1 && words[18]==0 && words[19]==4,
         "second texture bucket selects its nonzero roster ID");
    std::printf("PASS World %s indirect with distinct texture buckets, stable poses and color/depth.\n",
        counted ? "counted" : "fixed-length");
}

void indirect_pixels() {
    const bool counted=g_gpu.world_indirect_count;
    indirect_pixels(false);
    if(counted) indirect_pixels(true);
}

#endif

void model_pixels() {
    for (unsigned program:{6u,9u}) for (bool textured:{false,true}) {
        initialize(PSMCT32);
        Layer layer;layer.color=0x80684828u;layer.blend=Blend::over;
        if (textured) {
            layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d4000ull;
            layer.texels.fill(0x80684828u);
        }
        auto item=recipe(layer,PSMCT32,0x5101);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (unsigned i=0;i<geometry->count;++i) {
            auto &vertex=geometry->vertices[i];
            const auto rgba=textured?0x80808080u:layer.color;
            vertex.extra={float(rgba&255u),float((rgba>>8)&255u),float((rgba>>16)&255u),float(rgba>>24)};
        }
        item.source.geometry=std::move(geometry);
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=program;model->camera=model->normal=identity;
        model->clip={0,0,0,1000000};model->color={1,1,1,program==9?.5f:1.f};
        item.source.program=std::move(model);
        if (program==9) {
            if (textured) for(auto &texel:layer.texels)texel=(texel&0xffffffu)|(64u<<24);
            else layer.color=(layer.color&0xffffffu)|(64u<<24);
        }
        queue(item);const auto encoder=encode();
        oracle(read(encoder,SC.gen->color,SC.gen->depth),std::span(&layer,1),PSMCT32,
            program==9?"model material fade":"model source opacity");
    }
    std::puts("PASS PC materials: model source opacity and material fade use the same color/depth contract.");
}

void overlapping_coverage_pixels() {
    std::array<Layer,3> layers{};
    for (auto &layer:layers) {
        layer.blend=Blend::over;
        layer.alpha_test=true;layer.alpha_fail=1;layer.compare=3;
    }
    layers[0].color=0x303060c0u;layers[0].z=200;
    layers[1].color=0x60b05020u;layers[1].z=240;
    layers[2].color=0x30a0d010u;layers[2].z=240;
    const auto run=[&](unsigned triangles,bool joined,unsigned format=PSMCT24) {
        initialize(format);
        std::vector<Recipe> draws;
        for (unsigned i=0;i<triangles;++i) {
            auto draw=recipe(layers[i],format,i+1);
            if (format==PSMCT32) draw.state.ctx[0].frame|=0xffull<<56;
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
            mesh->count=3;
            draw.source.geometry=std::move(mesh);
            draws.push_back(std::move(draw));
        }
        if (joined) {
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*draws.front().source.geometry);
            for (unsigned i=1;i<draws.size();++i) {
                std::copy_n(draws[i].source.geometry->vertices.begin(),3,mesh->vertices.begin()+mesh->count);
                mesh->count+=3;
            }
            draws.front().source.geometry=std::move(mesh);
            draws.resize(1);
        }
        return render(draws);
    };
    for (const unsigned triangles:{2u,3u}) {
        const auto joined=run(triangles,true),ordered=run(triangles,false);
        need(joined.color==ordered.color && joined.depth==ordered.depth,
            "overlapping mixed coverage matches ordered triangle RGBA and depth");
        // The rejected alpha of triangle 0 blends before triangle 1 updates Z.
        // Triangle 2's tied depth rejects its failed gate even though it has color.
        constexpr unsigned at=12*width+16;
        const auto expected=compose(compose(background,layers[0].color,Blend::over,PSMCT24),
            layers[1].color,Blend::over,PSMCT24);
        for (unsigned shift=0;shift<32;shift+=8) {
            const auto actual=int((joined.color[at]>>shift)&255u);
            const auto channel=int((expected>>shift)&255u);
            need(std::abs(actual-channel)<=(shift==24 ? 0 : 1),"mixed coverage blended in triangle order");
        }
        need(joined.depth[at]==240.f/16777216.f,"mixed coverage kept the successful triangle depth");
    }
    // A front triangle with rejected color still occludes later accepted
    // triangles at both smaller and equal Z. Compare against the split gate
    // path with physical alpha masked.
    for (auto &layer:layers) layer.alpha_fail=2;
    std::swap(layers[0].z,layers[1].z);
    layers[2].color=0x60a0d010u;
    for (const unsigned triangles:{2u,3u}) {
        const auto joined=run(triangles,true),split=run(triangles,true,PSMCT32),ordered=run(triangles,false);
        need(joined.color==ordered.color && joined.depth==ordered.depth &&
            joined.color==split.color && joined.depth==split.depth,
            "ZB_ONLY fusion must preserve primitive order against the split coverage gates");
        constexpr unsigned at=12*width+16;
        need(joined.color[at]==background && joined.depth[at]==240.f/16777216.f,
            "a rejected near triangle occludes accepted triangles at smaller and equal depth");
    }
    std::puts("PASS PC coverage: overlapping triangles preserve ordered RGBA and strict D32 for FB_ONLY and ZB_ONLY.");
}

void pixels() {
    zb_only_pixels();
    pc_track_materials=true;pc_material_draws=0;
    unsigned cases=0;
    for(unsigned format:{PSMCT24,PSMCT32}) {
        for(unsigned alpha:{0u,1u,16u,63u,64u,127u,128u,192u,255u}) {
            Layer layer;layer.color=(alpha<<24)|0x00a16b35u;layer.blend=Blend::over;
            run({layer},format,"source-over");++cases;
        }
        for(auto blend:{Blend::add,Blend::reverse,Blend::reverse_over,Blend::difference})for(unsigned alpha:{32u,64u,127u,128u}) {
            Layer layer;layer.color=(alpha<<24)|0x00312573u;layer.blend=blend;
            run({layer},format,blend==Blend::add?"additive":blend==Blend::reverse?"reverse-subtractive":
                blend==Blend::reverse_over?"reverse source-over":"difference");++cases;
        }
        for(unsigned fail:{0u,1u,2u,3u}) {
            Layer leaf;leaf.z=200;leaf.blend=Blend::over;leaf.alpha_test=true;leaf.alpha_fail=fail;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d1000ull+fail);
            leaf.texels={0x802060a0u,0x202060a0u,0x802060a0u,0x202060a0u};
            Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
            run({leaf,behind},format,fail==0?"cutout":fail==1?"FB_ONLY core/fringe":fail==2?"ZB_ONLY core/fringe":"RGB_ONLY core/fringe");++cases;
        }
        // Port the zero-alpha depth hazard from the ordered-field experiment.
        // RGB source-over is a no-op, but passing alpha=0 still writes Z.
        // An FB_ONLY alpha failure at the same Z must leave the later layer visible.
        Layer transparent;transparent.z=200;transparent.color=0x00482571u;
        transparent.blend=Blend::over;transparent.alpha_test=true;
        Layer later;later.y=24;later.h=20;later.z=150;later.color=0x806b2517u;
        transparent.reference=0;
        run({transparent,later},format,"zero-alpha pass still occludes later color");++cases;
        transparent.reference=1;transparent.alpha_fail=1;
        run({transparent,later},format,"zero-alpha FB_ONLY failure preserves earlier depth");++cases;
        Layer rising;rising.z=100;rising.dx=96;rising.color=0x804836c0u;
        Layer falling= rising;falling.z=196;falling.dx=-96;falling.color=0x80b07623u;
        run({rising,falling},format,"crossing depth meshes");++cases;
        Layer tied=falling;tied.compare=3;tied.color=0x8000ffffu;
        run({falling,tied},format,"strict depth rejects equal mesh");++cases;
        std::vector<Layer> accumulation;
        for(unsigned i=0;i<8;++i) {
            Layer layer;layer.z=100+i;layer.color=(64u<<24)|(0x00583320u+i*0x00050307u);layer.blend=Blend::over;
            accumulation.push_back(layer);
        }
        run(accumulation,format,"eight transparent layers",8);++cases;
    }
    overlapping_coverage_pixels();
    model_pixels();
    std::cout<<"PC_ROUTE native_material_draws="<<pc_material_draws<<'\n';
    std::cout<<"PASS PC materials: "<<cases<<" CT24/CT32 source-over/reverse, additive/subtractive/difference, cutout, FB_ONLY/ZB_ONLY/RGB_ONLY, zero-alpha depth, crossing depth and bounded layer accumulation cases.\n";
}

#ifndef AT1_NATIVE_PC_ONLY
void narrow_depth_pixels() {
    for(unsigned depth_format:{0x32u,0x3au})for(unsigned format:{PSMCT24,PSMCT32}) {
        initialize(format,width,height,depth_format);
        Layer base;base.z=65530;base.color=0x80735231u;
        Layer transparent=base;transparent.x=16;transparent.w=16;
        transparent.z=65535;transparent.color=0x00482571u;
        transparent.blend=Blend::over;transparent.alpha_test=true;transparent.reference=0;
        Layer behind=base;behind.z=65534;behind.color=0x806b2517u;
        Layer tied=transparent;tied.compare=3;tied.color=0x80e0a020u;
        const std::array layers{base,transparent,behind,tied};
        std::vector<Recipe> recipes;
        for(unsigned i=0;i<layers.size();++i)
            recipes.push_back(recipe(layers[i],format,0x5500+i,depth_format));
        for(auto &item:recipes)queue(item);
        auto encoder=encode();
        auto &target=*SC.gen;
        // A real integer consumer requests export after all native draws;
        // it must observe the same ordered depth as the D32 attachment.
        target.depth_owner->ensure_integer(encoder,width,height,target.depth_view);
        std::array<unsigned,width*height> raw{};
        const auto buffer=gpu::make_buffer(sizeof raw,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=target.depth_owner->integer;
        auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffer;to.layout={0,width*4,height};
        const At1HalExtent3D extent{width,height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
        oracle(read(encoder,target.color,target.depth),layers,format,"Z16/Z16S native ordered depth and zero alpha");
        need(read_replay_buffer(buffer,sizeof raw,raw.data()),"read demanded narrow integer depth");
        at1HalBufferRelease(buffer);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const bool inside=x>=8 && x<56 && y>=4 && y<44;
            const auto expected=!inside?0u:x>=16 && x<32?65535u:65534u;
            need(raw[y*width+x]==expected,"narrow integer export lost zero-alpha occlusion or strict Z ties");
        }
    }
    std::puts("PASS PC Z16/Z16S: CT24/CT32 zero-alpha depth, strict ties and demanded R32 export.");
}

void filtered_coverage_pixels() {
    for(unsigned format:{PSMCT24,PSMCT32}) {
        Layer leaf;leaf.w=32;leaf.z=200;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=2;leaf.reference=64;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5600ull;
        // A one-byte threshold distinguishes neighbors even though their RGB
        // is the same. Avoid an exact half-texel tie in the raster oracle.
        leaf.texels={0x3f204080u,0x41204080u,0x3f204080u,0x41204080u};
        Layer behind;behind.z=150;behind.color=0x806b2517u;
        run({leaf,behind},format,"point texture alpha coverage");
        leaf.linear=true;
        run({leaf,behind},format,"linear texture alpha coverage at byte threshold");

        initialize(format);
        auto item=recipe(leaf,format,0x5601);
        // Fixed LOD 1, one declared lower level, linear minification.
        item.state.ctx[0].tex1=1ull|(1ull<<2)|(1ull<<5)|(4ull<<6)|(16ull<<32);
        const std::uint32_t mip=0x403861a2u;
        const auto mip_id=leaf.image+1;
        gpu::publish_image({{mip_id,0,0},1,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(&mip),sizeof mip}});
        item.source.mip_sources[0]={mip_id,0,0};
        std::vector<Recipe> recipes{item,recipe(behind,format,0x5602)};
        auto expected=leaf;expected.texels.fill(mip);
        const std::array layers{expected,behind};
        oracle(render(recipes),layers,format,"fixed mip LOD uses authored lower-level alpha and color");
    }
    std::puts("PASS PC filtering: CT24/CT32 point, linear threshold and fixed mip LOD.");
}
#endif

void overbright() {
    // The untextured World tint can exceed a byte before blending:
    // trunc(255 * 201 / 128) = 400. Clamping to UNORM before the half-weight
    // blend would silently turn the expected 200 into 127 or 128.
    for(unsigned format:{PSMCT24,PSMCT32})for(auto blend:{Blend::over,Blend::add,Blend::reverse,Blend::reverse_over,Blend::difference}) {
        initialize(format);
        Layer layer;layer.color=0x400000ffu;layer.blend=blend;
        auto item=recipe(layer,format,0x5001);item.source.tint=0x808080c9u;
        queue(item);
        const unsigned background_color=(blend==Blend::reverse || blend==Blend::difference)?0x00ffffffu:0u;
        const auto encoder=encode(true,background_color);
        const auto actual=read(encoder,SC.gen->color,SC.gen->depth);
        const unsigned covered=(format==PSMCT24?0u:64u<<24)|
            (blend==Blend::reverse?0x00ffff37u:blend==Blend::difference?72u:200u);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const bool inside=x+.5f>=layer.x && x+.5f<layer.x+layer.w &&
                y+.5f>=layer.y && y+.5f<layer.y+layer.h;
            const auto expected=inside?covered:background_color;
            const auto at=y*width+x;
            for(unsigned channel=0;channel<4;++channel) {
                const auto a=int((actual.color[at]>>(8*channel))&255u),b=int((expected>>(8*channel))&255u);
                if(unsigned(std::abs(a-b))>(channel==3?0u:1u)) {
                    std::cerr<<"extended source RGB: format="<<format<<" blend="<<unsigned(blend)
                        <<" pixel="<<x<<','<<y<<" got="<<std::hex<<actual.color[at]<<" expected="<<expected<<std::dec<<'\n';
                    throw std::runtime_error("PC blend clamped extended source RGB before applying its weight");
                }
            }
            need(std::abs(actual.depth[at]-(inside?100.f/16777216.f:0.f))<=1.f/16777216.f,
                 "extended source RGB retains attachment depth");
        }
    }
    std::puts("PASS PC materials: source RGB 400 at half weight yields 200; reverse subtract from 255 yields 55; extended difference yields 72.");
}

void texture_motion() {
    using namespace live;
    initialize(PSMCT32);
    Layer layer;layer.x=8;layer.w=16;layer.y=8;layer.h=24;layer.z=120;layer.blend=Blend::over;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d2000ull;layer.texels.fill(0x40735129u);
    auto recipe0=recipe(layer,PSMCT32,0x3001);
    const auto left=queue(recipe0);auto encoded=encode();
    auto first=read(encoded,SC.gen->color,SC.gen->depth);oracle(first,std::span(&layer,1),PSMCT32,"original texture");
    recipe0.source.frame=2;recipe0.source.source.camera.sample=2;
    auto &camera=recipe0.source.source.camera;
    camera.eye={-12,0,0,1};camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
    const auto right=queue(recipe0);encoded=encode();
    oracle(read(encoded,SC.gen->color,SC.gen->depth),std::span(&layer,1),PSMCT32,"camera endpoint",1,12);
    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x50434d;opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion->native;frame.picture=1;
    const OrderedSceneFrame::WorldKey key{recipe0.source.lifetime,recipe0.source.instance};
    frame.world_nodes.emplace(key,left);frame.actions.emplace_back(left);
    auto next=frame;next.identity=std::make_shared<const unsigned>(0);next.picture=2;next.world_nodes.at(key)=right;
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x50434d,width,height},0x50434d,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain PC material motion target");
    const auto sample=[&](::at1::scene_motion::Sample phase) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(next,encoder),"prepare PC material camera pair");
        need(frame.record_sample(next,phase,encoder,*output),"sample PC material camera pair");
        return read(encoder,output->color(),output->depth());
    };
    const auto midpoint=sample({1,2});oracle(midpoint,std::span(&layer,1),PSMCT32,"camera midpoint",1,6);
    oracle(sample({1,4}),std::span(&layer,1),PSMCT32,"camera quarter",1,3);
    Layer changed=layer;changed.texels.fill(0x40672517u);publish(changed);
    ++recipe0.source.frame;++camera.sample;
    queue(recipe0);encoded=encode();
    oracle(read(encoded,SC.gen->color,SC.gen->depth),std::span(&changed,1),PSMCT32,"replacement image",1,12);
    gpu::retire_images(layer.image);hw::scene_world_retire_range(unsigned(recipe0.source.resource),1);
    oracle(sample({1,2}),std::span(&layer,1),PSMCT32,"retained pair after image replacement and owner retirement",1,6);

    // At a fixed pose, a one-texel phase shift selects another column of
    // the same atlas. Coverage and depth are identical on both source turns.
    Layer atlas=layer;
    atlas.image=at1_tim2_transfer::kNativeSourceBit|0x50434d2100ull;
    atlas.blend=Blend::replace;
    atlas.texels={0x80473129u,0x80651975u,0x803e5c27u,0x803b2f6au};
    auto stationary=recipe(atlas,PSMCT32,0x3002);
    const auto original=queue(stationary);
    const auto original_pixels=read(encode(),SC.gen->color,SC.gen->depth);
    oracle(original_pixels,std::span(&atlas,1),PSMCT32,"original stationary atlas phase",0);

    auto phase=std::make_shared<scene_source::WorldGeometry>(*stationary.source.geometry);
    ++phase->revision;
    for (auto &vertex:std::span(phase->vertices).first(phase->count)) vertex.uv[0]+=.5f;
    stationary.source.geometry=std::move(phase);
    ++stationary.source.frame;
    const auto advanced=queue(stationary);
    const auto advanced_pixels=read(encode(),SC.gen->color,SC.gen->depth);
    atlas.texels[0]=atlas.texels[1];atlas.texels[2]=atlas.texels[3];
    oracle(advanced_pixels,std::span(&atlas,1),PSMCT32,"advanced stationary atlas phase",0);
    need(advanced_pixels.color!=original_pixels.color && advanced_pixels.depth==original_pixels.depth,
         "switching a stationary atlas phase changes RGBA and preserves depth");

    const OrderedSceneFrame::WorldKey atlas_key{stationary.source.lifetime,stationary.source.instance};
    auto before=frame;before.identity=std::make_shared<const unsigned>(0);
    before.world_nodes={{atlas_key,original}};before.actions={original};
    auto after=before;after.identity=std::make_shared<const unsigned>(0);++after.picture;
    after.world_nodes.at(atlas_key)=advanced;after.actions={advanced};
    need(!before.moves_to(after),"a stationary atlas phase switch requested an interpolated frame");
    std::cout<<"PASS stationary Qmap atlas phase switches exact RGBA, preserves Z and refuses interpolation.\n";
    std::cout<<"PASS PC materials: camera endpoints/quarter/midpoint, immutable image replacement and retained interpolation resource lifetime.\n";
}

void benchmark(unsigned warmup,unsigned samples) {
    initialize(PSMCT24,2560,1440);
    pc_track_materials=true;
    need(at1HalTextureGetWidth(SC.gen->color)==2560 && at1HalTextureGetHeight(SC.gen->color)==1440,
         "World benchmark must allocate a native QHD attachment");
    std::vector<Recipe> recipes;
    for(unsigned i=0;i<32;++i) {
        Layer layer;layer.x=2+(i*7)%46;layer.y=2+(i*11)%30;layer.w=16;layer.h=14;layer.z=100+i;
        layer.color=((i%4?64u:128u)<<24)|(0x00483b24u+i*0x00010305u);layer.blend=Blend::over;
        layer.alpha_test=true;layer.alpha_fail=1;layer.reference=64;
        recipes.push_back(recipe(layer,PSMCT24,0x4000+i));
    }
    std::uint64_t frame=0;
    const auto render_frame=[&] {
        ++frame;
        for(auto &item:recipes) {
            item.source.frame=frame;auto &camera=item.source.source.camera;camera.sample=frame;
            camera.view[3][0]=float(frame%4)*.125f;
            queue(item);
        }
        submit(encode());
    };
    constexpr unsigned batch=4;
    for(unsigned i=0;i<warmup;++i) {for(unsigned j=0;j<batch;++j)render_frame();fence();}
    std::cout<<"WORLD_WORKLOAD width=2560 height=1440 meshes=32 triangles=64 batch="<<batch
        <<" warmup="<<warmup<<" samples="<<samples<<" readback=0\n";
    for(unsigned i=0;i<samples;++i) {
        world_color_copies=world_depth_copies=world_raster_draws=world_passes=world_field_passes=world_compute_dispatches=0;
        world_color_copy_bytes=world_depth_copy_bytes=0;pc_material_draws=0;
        measure_world=true;
        const auto start=std::chrono::steady_clock::now();
        for(unsigned j=0;j<batch;++j)render_frame();
        const auto submitted=std::chrono::steady_clock::now();fence();
        const auto completed=std::chrono::steady_clock::now();measure_world=false;
        using Ms=std::chrono::duration<double,std::milli>;
        std::cout<<"WORLD_SAMPLE "<<Ms(submitted-start).count()/batch<<' '<<Ms(completed-start).count()/batch
            <<" color_copies="<<world_color_copies<<" depth_copies="<<world_depth_copies
            <<" color_bytes="<<world_color_copy_bytes<<" depth_bytes="<<world_depth_copy_bytes
            <<" raster_draws="<<world_raster_draws<<" passes="<<world_passes
            <<" field_passes="<<world_field_passes<<" dispatches="<<world_compute_dispatches
            <<" pc_material_draws="<<pc_material_draws<<'\n';
    }
}
} // namespace pc_material_test
