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
    std::array<Recipe,6> items{first,first,first,first,recipe(other,PSMCT24,0x5105),recipe(other,PSMCT24,0x5106)};
    for(unsigned i=4;i<items.size();++i) {
        items[i].source.geometry=first.source.geometry;
        items[i].source.resource=first.source.resource;
        items[i].source.model=first.source.model;
    }
    constexpr std::array<float,6> shifts{0,2000,12,4,36,32};
    constexpr std::array<float,6> depths{0,0,-20,50,73,71};
    std::array<Layer,6> expected{};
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
    need(world_indirect_calls==2 && world_indirect_capacity==6,
         "same-texture World nodes share a bucket and the other image starts a second bucket");
    const auto output=gpu::make_buffer(world_indirect_bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    at1HalEncoderCopyBufferToBuffer(encoder,g_gpu.world_indirect_commands,0,output,0,world_indirect_bytes);
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,PSMCT24,"indirect textured instance coverage",3);
    std::array<std::uint32_t,world_indirect_limit*8> words{};
    need(read_replay_buffer(output,sizeof words,words.data()),"read GPU generated draw list");
    at1HalBufferRelease(output);
    need(words[world_indirect_limit*4]==3 && words[(world_indirect_limit+1)*4]==2,
         "GPU count excludes the offscreen instance and preserves the second bucket");
    constexpr std::array<unsigned,3> visible{0,2,3};
    for(unsigned i=0;i<visible.size();++i)
        need(words[i*4]==6 && words[i*4+1]==1 && words[i*4+3]==visible[i],
             "GPU compacts arguments in original order with correct firstInstance");
    need(words[12]==0 && words[13]==0 && words[14]==0 && words[15]==0,
         "unused indirect records are cleared");
    need(words[16]==6 && words[17]==1 && words[19]==4,
         "second texture bucket selects its nonzero roster ID");
    need(words[20]==6 && words[21]==1 && words[23]==5,
         "second texture bucket retains both authored instances");
    std::printf("PASS World %s indirect with distinct texture buckets, stable poses and color/depth.\n",
        counted ? "counted" : "fixed-length");
}

// Every publication has its own geometry. Nonzero local/vertex offsets,
// multiple primitive records, a culled hole and retained old publications
// must preserve their authored pixels when the shared pages roll over.
void pooled_geometry_pixels(bool counted) {
    initialize(PSMCT24);
    g_gpu.world_indirect_count=counted;
    std::vector<Recipe> recipes;
    std::vector<Layer> expected;
    std::vector<std::shared_ptr<const WorldInstance>> retained;
    for(unsigned i=0;i<7;++i) {
        Layer layer;layer.x=3+20*(i%3);layer.y=4+20*(i/3);layer.w=12;layer.h=12;
        layer.z=100+i*4;layer.color=0x80306040u+i*0x00050403u;
        auto item=recipe(layer,PSMCT24,0x6800+i);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        const auto vertex=[&](unsigned at,float x,float y) {
            mesh->vertices[at].local={x,y,layer.z,1};mesh->vertices[at].rgba=layer.color;
        };
        if(i==1 || i==2) {
            mesh->count=4;mesh->topology=i==1 ? scene_source::WorldTopology::strip : scene_source::WorldTopology::fan;
            vertex(0,layer.x,layer.y);vertex(1,layer.x+layer.w,layer.y);
            vertex(2,i==1?layer.x:layer.x+layer.w,layer.y+layer.h);
            vertex(3,i==1?layer.x+layer.w:layer.x,layer.y+layer.h);
        } else if(i==3) {
            mesh->count=4;mesh->topology=scene_source::WorldTopology::rectangle;
            vertex(0,layer.x,layer.y);vertex(1,layer.x+layer.w/2,layer.y+layer.h);
            vertex(2,layer.x+layer.w/2,layer.y);vertex(3,layer.x+layer.w,layer.y+layer.h);
        } else if(i==4) {
            mesh->count=2;mesh->topology=scene_source::WorldTopology::points;
            vertex(0,layer.x,layer.y);vertex(1,layer.x+5,layer.y+5);
            layer.w=layer.h=1;
            auto second=layer;second.x+=5;second.y+=5;expected.push_back(second);
        } else if(i==5) {
            mesh->count=2;mesh->topology=scene_source::WorldTopology::lines;
            // Authored line coverage excludes its terminal endpoint.
            vertex(0,layer.x,layer.y);vertex(1,layer.x+layer.w,layer.y);layer.h=1;
        } else if(i==6) {
            for(auto &v:std::span(mesh->vertices).first(mesh->count))v.local[0]+=2000;
            layer.x+=2000;
        }
        item.source.prim=(item.source.prim&~7u)|unsigned(mesh->topology);item.state.prim=item.source.prim;
        item.source.geometry=std::move(mesh);
        retained.push_back(queue(item));recipes.push_back(std::move(item));expected.push_back(layer);
    }
    world_raster_draws=world_indirect_calls=world_indirect_capacity=0;measure_world=true;
    const auto encoder=encode();measure_world=false;
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,PSMCT24,"distinct pooled geometry topologies");
    std::printf("WORLD_POOLED counted=%u meshes=7 draws=%u buckets=%u candidates=%u\n",
        unsigned(counted),world_raster_draws,world_indirect_calls,world_indirect_capacity);

    // Repeated asset revisions retire their cache key while retained frames
    // keep the first publication. Enough small resources fill several pages
    // without requiring a private allocator-capacity assertion.
    for(unsigned revision=2;revision<3002;++revision) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*recipes.front().source.geometry);
        mesh->revision=revision;mesh->vertices[0].local[0]+=float(revision);
        hw::scene_world_prepare({0x6800,recipes.front().source.lifetime,std::move(mesh)});
    }
    auto replacement=recipes.front();
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*replacement.source.geometry);
    mesh->revision=3002;
    auto changed=replacement.layer;changed.color=0x80b06020u;
    for(auto &v:std::span(mesh->vertices).first(mesh->count))v.rgba=changed.color;
    replacement.source.geometry=std::move(mesh);++replacement.source.frame;
    queue(replacement);
    oracle(read(encode(),SC.gen->color,SC.gen->depth),std::span(&changed,1),PSMCT24,
        "new geometry revision after shared page rollover");
    hw::scene_world_retire_range(0x6800,7);

    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x50434d;
    opening.motion_clear=std::array<std::uint8_t,4>{background&255u,(background>>8)&255u,
        (background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion->native;frame.picture=1;
    for(const auto &node:retained) {
        const auto &source=node->source.object;
        frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{source.lifetime,source.instance},node);
        frame.actions.emplace_back(node);
    }
    const auto target=::at1::wgpu_scene::HeldSceneTarget::retain({0x50434d,width,height},0x50434d,
        staging->color,staging->depth,0xffffffu);
    need(bool(target),"retain pooled geometry replay target");
    const auto sample=at1HalBeginEncoding(g_device,nullptr);
    need(frame.prepare_pair(frame,sample),"prepare retained pooled geometry");
    need(frame.record_sample(frame,{1,2},sample,*target),"record retained pooled geometry");
    oracle(read(sample,target->color(),target->depth()),expected,PSMCT24,
        "retained pooled geometry after revisions and owner retirement");
    std::printf("PASS World %s distinct mesh pages retain triangle/strip/fan/rectangle/point/line RGBA and D32.\n",
        counted ? "counted" : "fixed-length");
}

void indirect_pixels() {
    const bool counted=g_gpu.world_indirect_count;
    indirect_pixels(false);pooled_geometry_pixels(false);
    if(counted) {indirect_pixels(true);pooled_geometry_pixels(true);}
}

// Cross parameter-page and command-window boundaries with real source
// records. Mixed coverage stays between identical indirect materials, and
// camera-cache eviction cannot retire a deferred direct draw's binding.
void indirect_sections_pixels(bool counted,unsigned instances,bool fragmented=false) {
    initialize(PSMCT24);
    hw::scene_motion_capture(true);
    need(g_gpu.world_indirect,"ordered World fixture needs indirect firstInstance");
    g_gpu.world_indirect_count=counted;
    Layer layer;layer.x=4;layer.y=4;layer.w=8;layer.h=8;layer.z=100;
    layer.color=0x403060b0u;layer.blend=Blend::over;layer.compare=3;
    auto first=recipe(layer,PSMCT24,0x5200);
    first.source.model=identity;
    Layer leaf=layer;leaf.alpha_test=true;leaf.alpha_fail=1;
    leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5201ull;
    leaf.texels={0x2060b030u,0x60b03060u,0x2060b030u,0x60b03060u};
    std::vector<Layer> expected;
    std::vector<std::shared_ptr<const WorldInstance>> held;
    for(unsigned i=0;i<instances;++i) {
        auto item=first;
        item.source.instance=0x5200+i;
        const float x=i%37==0 ? 2000.f : float((i%6)*8);
        const float y=float(((i/6)%5)*8),z=float((i%7)*4);
        item.source.model[3]={x,y,z,1};
        auto input=layer;input.x+=x;input.y+=y;input.z+=z;
        if(fragmented) {
            input.compare=2+(i&1u);
            item.state.ctx[0].test=(1u<<16)|(std::uint64_t(input.compare)<<17);
        }
        held.push_back(queue(item));expected.push_back(input);
        if(fragmented || i%17!=8)continue;
        auto cutout=leaf;cutout.x+=float((i%6)*8);cutout.y+=y;cutout.z+=z+2;
        auto direct=recipe(cutout,PSMCT24,0x10000+i);
        // Distinct immutable camera uniforms exercise eviction while the
        // matching model translation keeps the independent oracle unchanged.
        const float camera=float(i+1)/4;
        direct.source.model=identity;direct.source.model[3][0]=-camera;
        direct.source.source.camera.view[3][0]=camera;
        held.push_back(queue(direct));expected.push_back(cutout);
    }
    hw::scene_prepare();flush_world_parameters();fence();
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    clear(encoder,*SC.gen);
    world_passes=world_raster_draws=world_compute_dispatches=0;
    world_indirect_calls=world_indirect_capacity=0;
    measure_world=true;
    const auto begin=std::chrono::steady_clock::now();
    if(const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
        at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
    }
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
    measure_world=false;
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,PSMCT24,
        "ordered direct/indirect sections with page rollover",3);
    // Work counters are diagnostics, not the behavioral acceptance oracle.
    std::printf("WORLD_SECTIONS counted=%u instances=%u passes=%u dispatches=%u draws=%u record_us=%.3f\n",
        unsigned(counted),instances,world_passes,world_compute_dispatches,world_raster_draws,elapsed);

    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x504352;
    opening.motion_clear=std::array<std::uint8_t,4>{background&255u,(background>>8)&255u,
        (background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion->native;frame.picture=1;frame.trace=true;
    for (const auto &node:held) {
        frame.world_nodes.emplace(OrderedSceneFrame::WorldKey{
            node->source.object.lifetime,node->source.object.instance},node);
        frame.actions.emplace_back(node);
    }
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x504352,width,height},0x504352,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain ordered World section target");
    const auto sample=[&](::at1::scene_motion::Sample phase) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(frame,encoder),"prepare held ordered World sections");
        need(frame.record_sample(frame,phase,encoder,*output),"record held ordered World sections");
        oracle(read(encoder,output->color(),output->depth()),expected,PSMCT24,
            fragmented ? "fragmented retained direct section" :
                         "retained section topology with direct coverage and page rollover",3);
    };
    if(fragmented) {
        const auto cancelled=at1HalBeginEncoding(g_device,nullptr);
        need(frame.prepare_pair(frame,cancelled),"prepare fragmented retained section");
        need(frame.record_sample(frame,{1,2},cancelled,*output),"record cancelled direct section");
        at1HalEncoderRelease(cancelled);
    }
    for (const auto phase:std::array<::at1::scene_motion::Sample,4>{{{1,4},{3,4},{1,2},{1,4}}}) sample(phase);
    if(fragmented) {
        // Changing the batching policy invalidates the plan. Neither a
        // discarded direct recording nor a generated roster owns pixels.
        const auto threshold=std::exchange(g_gpu.world_indirect_min_batch,1u);
        sample({1,2});
        g_gpu.world_indirect_min_batch=threshold;
        sample({3,4});
    }
}

void indirect_retained_pages_pixels(bool counted) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"retained World fixture needs indirect firstInstance");
    g_gpu.world_indirect_count=counted;
    Layer anchor;anchor.x=0;anchor.y=0;anchor.w=6;anchor.h=6;anchor.z=80;anchor.compare=3;
    anchor.color=0x803060b0u;
    auto old=recipe(anchor,PSMCT24,0x6401);old.source.model=identity;
    const auto old_node=queue(old);
    Layer tile=anchor;tile.z=100;tile.color=0x80b06030u;
    auto recent=recipe(tile,PSMCT24,0x6500);recent.source.model=identity;
    std::shared_ptr<const WorldInstance> recent_node;
    // Populate ordinary persistent owners on successive immutable pages,
    // then keep both publications alive across the submission boundary.
    for(unsigned i=0;i<130;++i) {
        recent.source.instance=0x6500+i;
        recent.source.model[3][0]=i==129 ? 8.f : 2000.f+float(i);
        recent_node=queue(recent);
    }
    submit(encode());fence();
    need(old_node->uniform.slice.buffer!=recent_node->uniform.slice.buffer,
         "retained fixture owns distinct old and recent pose pages");

    std::vector<Layer> expected;
    for(unsigned i=0;i<40;++i) {
        old.source.frame=2;
        queue(old);expected.push_back(anchor);
        auto item=recent;
        item.source.frame=2;item.source.instance=0x6600+i;
        const float x=i%11==10 ? 2000.f : float(8*(1+i%7));
        const float y=float(8*(i/7)),z=float(i);
        item.source.model[3]={x,y,z,1};
        queue(item);
        auto input=tile;input.x+=x;input.y+=y;input.z+=z;expected.push_back(input);
    }
    // Alternating retained and new poses crosses more command windows than
    // one section can own. Cull holes and isolated colored tiles expose an
    // overwritten earlier window without depending on an internal pass count.
    hw::scene_prepare();flush_world_parameters();fence();
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    clear(encoder,*SC.gen);
    world_passes=world_raster_draws=world_compute_dispatches=0;
    measure_world=true;
    if(const auto compute=hw::scene_encode(encoder,~0u,nullptr,nullptr)) {
        at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
    }
    measure_world=false;
    oracle(read(encoder,SC.gen->color,SC.gen->depth),expected,PSMCT24,
        "alternating retained/new World pose pages across section capacity");
    std::printf("WORLD_RETAINED_PAGES counted=%u pairs=40 passes=%u dispatches=%u draws=%u\n",
        unsigned(counted),world_passes,world_compute_dispatches,world_raster_draws);
}

void indirect_sections_pixels() {
    const bool counted=g_gpu.world_indirect_count;
    for (const auto instances:{300u,2200u}) {
        indirect_sections_pixels(false,instances);
        if(counted)indirect_sections_pixels(true,instances);
    }
    indirect_sections_pixels(false,300,true);
    indirect_retained_pages_pixels(false);
    if(counted)indirect_retained_pages_pixels(true);
    std::puts("PASS ordered World sections retain coverage, depth, camera leases and culled instances across pages.");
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
    for (unsigned format:{PSMCT24,PSMCT32}) for (unsigned fail:{1u,2u,3u}) {
    std::array<Layer,3> layers{};
    for (auto &layer:layers) {
        layer.blend=Blend::over;
        layer.alpha_test=true;layer.alpha_fail=fail;layer.compare=3;
        layer.zwrite=fail!=3;
    }
    layers[0].color=0x303060c0u;layers[0].z=200;
    layers[1].color=0x60b05020u;layers[1].z=240;
    layers[2].color=0x30a0d010u;layers[2].z=240;
    const auto run=[&](unsigned triangles,bool joined) {
        initialize(format);
        std::vector<Recipe> draws;
        for (unsigned i=0;i<triangles;++i) {
            auto draw=recipe(layers[i],format,i+1);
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
        // The first and last triangles reject alpha. ZB_ONLY still occludes,
        // FB_ONLY contributes color before the middle triangle writes Z, and
        // read-only RGB_ONLY retains the middle triangle's stored opacity.
        constexpr unsigned at=12*width+16;
        auto expected=background;
        for(unsigned i=0;i<triangles;++i) {
            if (i==2 && fail!=3) continue;
            if (i!=1 && fail==2) continue;
            const auto prior_alpha=expected&0xff000000u;
            expected=compose(expected,layers[i].color,Blend::over,format);
            if(i!=1 && fail==3)expected=(expected&0xffffffu)|prior_alpha;
        }
        for (unsigned shift=0;shift<32;shift+=8) {
            const auto actual=int((joined.color[at]>>shift)&255u);
            const auto channel=int((expected>>shift)&255u);
            need(std::abs(actual-channel)<=(shift==24 ? 0 : 1),"mixed coverage blended in triangle order");
        }
        need(joined.depth[at]==(fail==3 ? 0.f : 240.f/16777216.f),"mixed coverage kept the successful triangle depth");
    }
    }
    std::puts("PASS PC coverage: overlapping triangles preserve ordered RGBA and strict D32.");
}

// Continuous material color has its own independent reference. Alpha stays
// discrete next to AREF even when color, tint, texture and fog are fractional.
void continuous_color_pixels() {
    struct Case { bool textured,linear,fog,conditional;unsigned function; };
    constexpr std::array cases{Case{false,false,false,false,0},Case{false,false,true,false,0},
        Case{true,false,false,false,0},Case{true,true,false,false,0},
        Case{true,true,true,true,0},Case{true,true,true,true,1},
        Case{true,true,true,true,2},Case{true,true,true,true,3}};
    constexpr std::array<unsigned,3> left{19,73,137},right{211,163,53},tint{201,173,149},fog_color{61,29,101};
    constexpr unsigned texture_rgb[4]={0x0065b33du,0x003217c1u,0x00a17b6bu,0x00d3a51fu};
    unsigned checked=0;
    for (unsigned format:{PSMCT24,PSMCT32}) for (unsigned index=0;index<cases.size();++index) {
        const auto test=cases[index];
        // Isolate hardware UNORM filtering from color-gain rounding. The
        // conditional cases below exercise modulation/fog with exact taps.
        const bool filter_only=test.textured && test.linear && !test.conditional;
        const auto low=filter_only ? std::array<unsigned,3>{128,128,128} : left;
        const auto high=filter_only ? low : right;
        const auto gain=filter_only ? low : tint;
        initialize(format);
        Layer layer;layer.w=32;layer.z=200;layer.blend=Blend::over;
        layer.alpha_test=true;layer.alpha_fail=2;
        layer.reference=test.conditional ? (test.function==2 ? 80u : 64u) : 0u;
        layer.linear=test.linear;
        const unsigned vertex_alpha=!test.textured ? 64u : test.function>=2 ? 16u : 128u;
        if(test.textured) {
            layer.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d5800ull+index);
            for(unsigned i=0;i<4;++i)layer.texels[i]=texture_rgb[i]|((filter_only ? 128u : i&1 ? 65u : 63u)<<24);
        }
        auto item=recipe(layer,format,0x5801);
        item.source.tint=0x80000000u|gain[0]|(gain[1]<<8)|(gain[2]<<16);
        item.source.fog=201.3f;
        item.state.fogcol=fog_color[0]|(fog_color[1]<<8)|(fog_color[2]<<16);
        if(test.textured)item.state.ctx[0].tex0|=std::uint64_t(test.function)<<35;
        if(test.fog)item.source.prim|=32u;
        item.state.prim=item.source.prim;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for(auto &vertex:std::span(mesh->vertices).first(mesh->count)) {
            const bool at_right=vertex.uv[0]!=0;
            const auto &rgb=at_right ? high : low;
            vertex.rgba=rgb[0]|(rgb[1]<<8)|(rgb[2]<<16)|(vertex_alpha<<24);
            vertex.fog=at_right ? 243.75f : 27.25f;
        }
        item.source.geometry=std::move(mesh);
        queue(item);const auto encoder=encode();
        const auto actual=read(encoder,SC.gen->color,SC.gen->depth);
        unsigned rejected=0,accepted=0;
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const double u=(x+.5-layer.x)/layer.w,v=(y+.5-layer.y)/layer.h;
            const bool inside=u>=0 && u<1 && v>=0 && v<1;
            unsigned expected=background;
            if(inside) {
                std::array<double,4> sample{};
                if(test.textured)for(unsigned channel=0;channel<4;++channel) {
                    const auto tap=[&](unsigned i){return double((layer.texels[i]>>(8*channel))&255u);};
                    if(test.linear) {
                        const double fu=std::clamp(u*2-.5,0.,1.),fv=std::clamp(v*2-.5,0.,1.);
                        sample[channel]=std::lerp(std::lerp(tap(0),tap(1),fu),std::lerp(tap(2),tap(3),fu),fv);
                    } else sample[channel]=tap(unsigned(v*2)*2+unsigned(u*2));
                }
                const unsigned texture_alpha=unsigned(std::lround(sample[3]));
                unsigned alpha=vertex_alpha;
                if(test.textured)alpha=test.function==0 ? std::min(texture_alpha*vertex_alpha/128,255u) :
                    test.function==2 ? std::min(texture_alpha+vertex_alpha,255u) : texture_alpha;
                const bool pass=alpha>=layer.reference;
                if(pass) {
                    ++accepted;
                    expected=format==PSMCT24 ? background&0xff000000u : alpha<<24;
                    for(unsigned channel=0;channel<3;++channel) {
                        double color=std::lerp(double(low[channel]),double(high[channel]),u)*gain[channel]/128.;
                        if(test.textured)color=test.function==1 ? sample[channel] :
                            std::clamp(color*sample[channel]/128.+(test.function>=2 ? vertex_alpha : 0u),0.,255.);
                        if(test.fog) {
                            const double fog=std::lerp(27.25,243.75,u)*double(item.source.fog)/255.;
                            color=(fog*color+(255.-fog)*fog_color[channel])/256.;
                        }
                        const double opacity=double(alpha)/128.,destination=(background>>(8*channel))&255u;
                        const auto stored=std::clamp(std::lround(color*opacity+destination*(1.-opacity)),0l,255l);
                        expected|=unsigned(stored)<<(8*channel);
                    }
                } else ++rejected;
            }
            const auto at=y*width+x;
            for(unsigned channel=0;channel<4;++channel) {
                const int got=(actual.color[at]>>(8*channel))&255u,wanted=(expected>>(8*channel))&255u;
                if(std::abs(got-wanted)>(channel==3 ? 0 : 1)) {
                    std::cerr<<"continuous PC color: format="<<format<<" case="<<index<<" pixel="<<x<<','<<y
                        <<" got="<<std::hex<<actual.color[at]<<" expected="<<expected<<std::dec<<'\n';
                    throw std::runtime_error("continuous native color differs from independent material equation");
                }
            }
            need(actual.depth[at]==(inside ? 200.f/16777216.f : 0.f),
                "continuous RGB changed native depth, including rejected ZB_ONLY coverage");
        }
        need(accepted && (!test.conditional || rejected),"continuous material exercised both sides of its alpha gate");
        ++checked;
    }
    std::cout<<"PASS PC continuous RGB: "<<checked
        <<" CT24/CT32 tint, point/linear TFX and authored fog cases preserve discrete alpha and depth.\n";
}

void pixels() {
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
        for(auto blend:{Blend::replace,Blend::over,Blend::add,Blend::reverse,Blend::reverse_over,Blend::difference}) {
            Layer leaf;leaf.z=200;leaf.zwrite=false;leaf.blend=blend;
            leaf.alpha_test=true;leaf.alpha_fail=3;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d1600ull;
            leaf.texels={0x802060a0u,0x202060a0u,0x802060a0u,0x202060a0u};
            Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
            run({leaf,behind},format,"RGB_ONLY independent alpha with read-only depth");++cases;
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
    continuous_color_pixels();
}

#ifndef AT1_NATIVE_PC_ONLY
void replacement_filter_pixels() {
    struct Chart { unsigned size,origin,mode,minimum,maximum; };
    const std::array charts{Chart{2,0,0,0,1},Chart{2,0,1,0,1},Chart{4,1,1,0,3},
        Chart{4,1,2,1,2},Chart{4,1,2,0,1},Chart{4,1,0,0,3}};
    const std::array texels{0x802a3c4eu,0x80605a32u,0x80324a6au,0x805a3662u};
    for(unsigned format:{PSMCT24,PSMCT32}) for(unsigned index=0;index<charts.size();++index) {
        initialize(format);
        const auto chart=charts[index];
        Layer layer;layer.linear=true;layer.alpha_test=true;layer.reference=64;
        layer.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d5700ull+index);
        layer.texels.fill(0x80808080u);
        auto item=recipe(layer,format,0x5701);
        auto &context=item.state.ctx[0];
        const auto exponent=chart.size==2 ? 1u : 2u;
        context.tex0=(context.tex0&~(255ull<<26))|(std::uint64_t(exponent)<<26)|(std::uint64_t(exponent)<<30);
        context.clamp=chart.mode|(chart.mode<<2)|(std::uint64_t(chart.minimum)<<4)|
            (std::uint64_t(chart.maximum)<<14)|(std::uint64_t(chart.minimum)<<24)|
            (std::uint64_t(chart.maximum)<<34);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for(auto &vertex:std::span(geometry->vertices).first(geometry->count))
            for(auto &coordinate:vertex.uv)coordinate=coordinate*1.5f-.25f;
        item.source.geometry=std::move(geometry);
        const std::vector<unsigned> stock(chart.size*chart.size,0x80808080u);
        gpu::publish_image({{layer.image,0,0},chart.size,chart.size,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(stock.data()),stock.size()*4}});
        auto image=std::make_shared<::at1::hd::Image>();
        image->width=image->height=2;image->format=4;
        image->blocks=std::vector<unsigned>(texels.begin(),texels.end());
        gpu::emit_all();
        SceneWorldDraw draw;draw.object=item.source;
        gpu::make_setup(item.state,draw.object.prim,draw.setup.data(),&context);
        gpu::make_mip(item.state,draw.object.prim,draw.mipmaps.data(),&context);
        draw.xy_offset={unsigned(context.xyoffset&65535u),unsigned(context.xyoffset>>32)&65535u};
        draw.color_resource=context.native_color;draw.depth_resource=context.native_depth;
        draw.width=context.native_width;draw.height=context.native_height;
        draw.native_image=gpu::bind_native_image(draw.setup.data(),draw.mipmaps.data(),draw.object.image_source);
        draw.replacement=gpu::hd_replacement(image,chart.origin,chart.origin,2,2);
        hw::scene_position(static_cast<std::uint32_t>(gpu::g_commands.size()));hw::scene_world_draw(draw);
        const auto encoder=encode();
        const auto actual=read(encoder,SC.gen->color,SC.gen->depth);
        const auto address=[&](int local) {
            int global=local+int(chart.origin);
            if(chart.mode==0)global=(global%int(chart.size)+int(chart.size))%int(chart.size);
            else if(chart.mode==1)global=std::clamp(global,0,int(chart.size)-1);
            else global=std::clamp(global,int(chart.minimum),int(chart.maximum));
            return unsigned(std::clamp(global-int(chart.origin),0,1));
        };
        for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            const bool inside=x+.5f>=layer.x && x+.5f<layer.x+layer.w &&
                y+.5f>=layer.y && y+.5f<layer.y+layer.h;
            unsigned expected=background;
            if(inside) {
                const double u=((x+.5-layer.x)*1.5/layer.w-.25)*chart.size-chart.origin-.5;
                const double v=((y+.5-layer.y)*1.5/layer.h-.25)*chart.size-chart.origin-.5;
                const int ix=int(std::floor(u)),iy=int(std::floor(v));
                const auto fu=u-ix,fv=v-iy;
                expected=format==PSMCT24 ? background&0xff000000u : 0x80000000u;
                for(unsigned channel=0;channel<3;++channel) {
                    const auto tap=[&](int px,int py) {return double((texels[address(py)*2+address(px)]>>(channel*8))&255u);};
                    const auto top=std::lerp(tap(ix,iy),tap(ix+1,iy),fu);
                    const auto bottom=std::lerp(tap(ix,iy+1),tap(ix+1,iy+1),fu);
                    expected|=unsigned(std::floor(std::lerp(top,bottom,fv)+.5))<<(channel*8);
                }
            }
            const auto at=y*width+x;
            for(unsigned channel=0;channel<4;++channel)
                need(std::abs(int((actual.color[at]>>(channel*8))&255u)-int((expected>>(channel*8))&255u))<=
                    (channel==3 ? 0 : 1),"filtered replacement changed chart edge or stored opacity");
            need(std::abs(actual.depth[at]-(inside ? layer.z/16777216.f : 0.f))<=1.f/16777216.f,
                "filtered replacement changed native depth");
        }
    }
    std::puts("PASS replacement filtering: repeat, clamp, cropped and region-clamped charts with proved alpha coverage.");
}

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
    replacement_filter_pixels();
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
    layer.alpha_test=true;layer.alpha_fail=2;layer.reference=64;
    auto recipe0=recipe(layer,PSMCT32,0x3001);
    const auto left=queue(recipe0);auto encoded=encode();
    auto first=read(encoded,SC.gen->color,SC.gen->depth);oracle(first,std::span(&layer,1),PSMCT32,"original texture");
    recipe0.source.frame=2;recipe0.source.source.camera.sample=2;
    auto &camera=recipe0.source.source.camera;
    camera.eye={-12,0,0,1};camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
    const auto right=queue(recipe0);encoded=encode();
    const auto right_pixels=read(encoded,SC.gen->color,SC.gen->depth);
    oracle(right_pixels,std::span(&layer,1),PSMCT32,"camera endpoint",1,12);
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

    // The image, material setup and pose stay fixed. The new tint crosses
    // AREF, writing depth while preserving every channel of the clear color.
    const auto same_d32=[](const Pixels &a,const Pixels &b) {
        return std::ranges::equal(std::as_bytes(std::span(a.depth)),std::as_bytes(std::span(b.depth)));
    };
    const auto tint=recipe0.source.tint;
    recipe0.source.tint=(tint&0x00ffffffu)|0x40000000u;
    ++recipe0.source.frame;++camera.sample;
    queue(recipe0);encoded=encode();
    const auto depth_only=read(encoded,SC.gen->color,SC.gen->depth);
    need(std::ranges::all_of(depth_only.color,[](unsigned color) { return color==background; }) &&
         same_d32(depth_only,right_pixels),"new opacity preserves clear RGBA and writes exact endpoint Z");
    const auto retained=sample({1,2});
    need(retained.color==midpoint.color && same_d32(retained,midpoint),
         "same-image opacity change preserves retained RGBA and D32 bit for bit");
    recipe0.source.tint=tint;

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
    atlas.alpha_test=false;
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
