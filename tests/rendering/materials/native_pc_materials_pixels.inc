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
    bool alpha_test=false,alpha_at_most=false,zwrite=true;
    std::array<unsigned,4> texels{};
    std::uint64_t image{};
    bool linear{}, upper_left_triangle{};
};
struct Pixels { std::vector<unsigned> color;std::vector<float> depth; };
struct Recipe {
    Layer layer;
    State state;
    scene_source::WorldDraw source;
};

void submit(At1HalEncoder encoder) {
    flush_world_parameters();
    const auto command=draw_trace::finish(encoder);
    need(command,"finish PC material frame");
    need(at1HalSubmit(g_queue,1,&command)!=0,"submit PC material frame");
    if(tail_trace::range().first)draw_trace::pending().submit(std::span(&command,1));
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
    // Clear the existing integer attachment alongside the scene's native depth.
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
    if(layer.alpha_test)
        state.test|=1u|((layer.alpha_at_most ? 3u : 5u)<<1)|(layer.reference<<4)|(layer.alpha_fail<<12);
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
            if(layer.upper_left_triangle &&
               (px-layer.x)/layer.w+(py-layer.y)/layer.h>=1)continue;
            const float next=std::floor(layer.z+(px-layer.x)*layer.dx/layer.w)/16777216.f;
            if(layer.compare==0 || (layer.compare==2 && next<z) || (layer.compare==3 && next<=z))continue;
            const auto source=shade(layer,px,py);
            const auto alpha=source>>24;
            const bool pass=!layer.alpha_test || (layer.alpha_at_most ? alpha<=layer.reference : alpha>=layer.reference);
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
// Inspect the standard non-indexed GPU indirect ABI at the HAL boundary.
struct IndirectWork { unsigned draws{},instances{},direct_calls{},api_calls{},backend_calls{}; };

IndirectWork verify_indirect_commands(std::span<const IndirectCall> calls,
        std::span<const At1HalEncoder> encoders,At1HalTexture color,At1HalTexture depth,
        std::span<const Layer> expected) {
    need(!calls.empty(),"fixture executed the GPU indirect path");
    constexpr unsigned draw_words=4;
    std::size_t n_words=0;
    for(const auto &call:calls)n_words+=draw_words*call.capacity+bool(call.counts);
    const auto output=gpu::make_buffer(n_words*sizeof(std::uint32_t),
        At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    std::size_t cursor=0;
    for(const auto &call:calls) {
        const auto bytes=draw_words*call.capacity*sizeof(std::uint32_t);
        at1HalEncoderCopyBufferToBuffer(call.encoder,call.arguments,call.offset,output,cursor,bytes);
        cursor+=bytes;
        if(call.counts) {
            at1HalEncoderCopyBufferToBuffer(call.encoder,call.counts,call.count_offset,output,cursor,sizeof(std::uint32_t));
            cursor+=sizeof(std::uint32_t);
        }
    }
    for(const auto encoder:encoders.first(encoders.size()-1))submit(encoder);
    oracle(read(encoders.back(),color,depth),expected,PSMCT24,
        "indirect textured instances preserve coverage and composition order",3);
    std::vector<std::uint32_t> words(n_words);
    need(read_replay_buffer(output,words.size()*sizeof(words[0]),words.data()),"read executed GPU arguments");
    at1HalBufferRelease(output);
    IndirectWork result;
    result.api_calls=calls.size();
    result.direct_calls=world_raster_draws-result.api_calls;
    cursor=0;
    for(const auto &call:calls) {
        result.backend_calls+=call.counts ? 1 : call.capacity;
        const auto end=cursor+draw_words*call.capacity;
        const auto count=call.counts ? words[end] : call.capacity;
        need(count<=call.capacity,"GPU draw count respects the supplied argument range");
        for(unsigned draw=0;draw<count;++draw) {
            const auto arg=cursor+draw*draw_words;
            if(words[arg] && words[arg+1]) {
                ++result.draws;
                result.instances+=words[arg+1];
            }
        }
        cursor=end+bool(call.counts);
    }
    return result;
}

IndirectWork verify_indirect(std::span<const Layer> expected,bool clear_target=true) {
    std::vector<IndirectCall> calls;
    capture_indirect_calls=&calls;
    world_raster_draws=0;
    measure_world=true;
    const auto encoder=encode(clear_target);
    measure_world=false;
    capture_indirect_calls=nullptr;
    return verify_indirect_commands(calls,std::span(&encoder,1),SC.gen->color,SC.gen->depth,expected);
}

void indirect_pixels(bool counted) {
    const auto run=[&](bool cull_one) {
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
        auto middle=layer;middle.h=18;middle.w=18;
        // A distinct geometry range in the same material can neither move
        // earlier nor be folded into the neighboring mesh's instances.
        std::array items{first,first,first,first,recipe(middle,PSMCT24,0x5105),first,recipe(other,PSMCT24,0x5107)};
        items.back().source.geometry=first.source.geometry;
        items.back().source.resource=first.source.resource;
        const std::array<float,items.size()> shifts{0,cull_one?2000.f:8.f,12,4,8,2,36};
        constexpr std::array<float,items.size()> depths{0,7,-20,50,54,60,73};
        std::array<Layer,items.size()> expected{};
        unsigned visible=0;
        for(unsigned i=0;i<items.size();++i) {
            auto &item=items[i];
            item.source.instance=first.source.instance+i;
            item.source.model=identity;
            item.source.model[3][0]=shifts[i];item.source.model[3][2]=depths[i];
            expected[i]=item.layer;expected[i].x+=shifts[i];expected[i].z+=depths[i];
            visible+=expected[i].x<width;
            queue(item);
        }
        const auto work=verify_indirect(expected);
        need(work.instances==visible,"GPU culling keeps every visible instance and omits the offscreen instance");
        need(work.draws<work.instances,"adjacent visible instances of the same mesh share a draw");
        return work;
    };
    const auto all=run(false),culled=run(true);
    need(all.draws==culled.draws,"culling one instance inside a compatible run does not split the run");
    std::printf("PASS World %s indirect preserves ordered color/depth and batches surviving instances.\n",
        counted ? "counted" : "fixed-length");
}

struct DrawSceneWitness {
    std::vector<Layer> layers;
    unsigned visible_objects{};

    void add(const Recipe &item,float sampled_x=0) {
        auto layer=item.layer;
        layer.x+=item.source.model[3][0]+sampled_x;
        layer.y+=item.source.model[3][1];
        layer.z+=item.source.model[3][2];
        const bool visible=layer.x<width && layer.y<height && layer.x+layer.w>0 && layer.y+layer.h>0;
        layers.push_back(layer);
        visible_objects+=visible;
        std::cout<<"[draw-object-witness] lifetime="<<item.source.lifetime<<" instance="<<item.source.instance
                 <<" visible="<<visible<<'\n';
    }

    void report(const char *route,unsigned frame,unsigned next,::at1::scene_motion::Sample sample,
                unsigned submissions,const IndirectWork &work) const {
        need(submissions>1 && work.direct_calls && work.api_calls && work.draws && work.instances,
             "telemetry fixture needs multiple submissions with direct and executed indirect work");
        std::cout<<"[draw-frame-witness] route="<<route<<" source="<<frame<<" next="<<next
                 <<" sample_offset="<<sample.offset_ns<<" sample_span="<<sample.span_ns
                 <<" submissions="<<submissions<<" source_objects="<<layers.size()<<" visible_objects="<<visible_objects
                 <<" direct_draw_calls="<<work.direct_calls<<" indirect_api_calls="<<work.api_calls
                 <<" indirect_backend_calls="<<work.backend_calls<<" indirect_draws="<<work.draws
                 <<" indirect_visible="<<work.instances<<'\n';
    }
};

void draw_frame_telemetry(unsigned frame_id) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"telemetry fixture needs GPU indirect firstInstance");
    g_gpu.world_indirect_count=false;
    need(tail_trace::includes(frame_id),"source telemetry fixture needs a selected trace range");
    draw_trace::begin_source(frame_id);
    DrawSceneWitness scene;
    unsigned submissions=0;
    IndirectWork work;
    {
        const draw_trace::Current trace(draw_trace::source_frame);
        // Keep one authored frame open across separately encoded regions.
        for(const unsigned origin:{4u,width/2+4u}) {
            Layer layer;layer.x=origin;layer.y=8;layer.w=24;layer.h=24;
            auto visible=recipe(layer,PSMCT24,100+origin);
            visible.source.model=identity;
            auto hidden=visible;
            ++hidden.source.instance;
            hidden.source.model[3][0]=2*width;
            Layer leaf=layer;leaf.alpha_test=true;leaf.alpha_fail=1;
            leaf.blend=Blend::over;leaf.compare=3;leaf.z=layer.z+10;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5700ull;
            leaf.texels={0x302060a0u,0x602060a0u,0x302060a0u,0x602060a0u};
            auto coverage=recipe(leaf,PSMCT24,200+origin);
            for(auto *item:{&visible,&hidden,&coverage}) {
                item->source.frame=frame_id;
                scene.add(*item);
                queue(*item);
            }
            const auto part=verify_indirect(scene.layers,submissions==0);
            work.draws+=part.draws;
            work.instances+=part.instances;
            work.direct_calls+=part.direct_calls;
            work.api_calls+=part.api_calls;
            work.backend_calls+=part.backend_calls;
            ++submissions;
        }
    }
    draw_trace::seal_source(frame_id);
    fence();
    scene.report("source",frame_id,0,{0,0},submissions,work);
}

void draw_sample_telemetry(unsigned frame_id) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"sample telemetry fixture needs GPU indirect firstInstance");
    hw::scene_motion_capture(true);
    Layer tile;tile.x=3;tile.y=4;tile.w=4;tile.h=4;tile.color=0x808a4736u;
    auto base=recipe(tile,PSMCT24,100);
    auto textured_tile=tile;
    textured_tile.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5702ull;
    textured_tile.texels.fill(0x80a5683du);
    auto textured=recipe(textured_tile,PSMCT24,1000);
    auto leaf=tile;leaf.x=12;leaf.y=15;leaf.w=24;leaf.h=8;leaf.z=tile.z+30;
    leaf.alpha_test=true;leaf.alpha_fail=1;leaf.blend=Blend::over;leaf.compare=3;
    leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5701ull;
    leaf.texels={0x302060a0u,0x602060a0u,0x302060a0u,0x602060a0u};
    constexpr unsigned before=0,after=4;
    constexpr ::at1::scene_motion::Sample phase{1,2};
    const auto distance=std::lerp(float(before),float(after),float(phase.offset_ns)/float(phase.span_ns));
    std::vector<Recipe> recipes;
    DrawSceneWitness scene;
    // Keep distinct texture runs and culled holes in a layered tile grid.
    // The grid describes the workload independently of GPU page capacities.
    for(const float depth:{0,8,2,12,4,16,6,20,10}) {
        for(unsigned y=0;y+tile.y+tile.h<=height;y+=8) {
            for(unsigned x=0;x+tile.x+tile.w+after<=width;x+=6) {
                const auto ordinal=recipes.size();
                auto item=ordinal%39<5 ? textured : base;
                item.source.instance=base.source.instance+ordinal;
                item.source.model[3]={float(ordinal%7==0 ? 2*width : x),float(y),depth,1};
                scene.add(item,distance);
                recipes.push_back(std::move(item));
            }
        }
    }
    recipes.push_back(recipe(leaf,PSMCT24,1001));
    scene.add(recipes.back(),distance);

    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x504357;
    opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &left=*staging->motion->native;left.picture=frame_id;
    auto right=left;right.picture=frame_id+1;
    right.identity=std::make_shared<const unsigned>(0);
    need(tail_trace::includes(left.picture) || tail_trace::includes(right.picture),
         "sample telemetry fixture needs a selected trace range");
    const auto publish_turn=[&](OrderedSceneFrame &turn,unsigned shift) {
        for(auto item:recipes) {
            item.source.frame=turn.picture;
            item.source.source.camera.sample=turn.picture;
            item.source.model[3][0]+=shift;
            const auto node=queue(item);
            turn.world_nodes.emplace(OrderedSceneFrame::WorldKey{item.source.lifetime,item.source.instance},node);
            turn.actions.emplace_back(node);
        }
        submit(encode());
    };
    publish_turn(left,before);publish_turn(right,after);

    const auto target=::at1::wgpu_scene::HeldSceneTarget::retain({0x504357,width,height},0x504357,
        staging->color,staging->depth,0xffffffu);
    need(bool(target),"retain telemetry sample target");
    const auto preparation=at1HalBeginEncoding(g_device,nullptr);
    need(left.prepare_pair(right,preparation),"prepare telemetry sample pair");
    submit(preparation);

    const std::array encoders{at1HalBeginEncoding(g_device,nullptr),at1HalBeginEncoding(g_device,nullptr)};
    std::vector<IndirectCall> calls;
    capture_indirect_calls=&calls;
    world_raster_draws=0;measure_world=true;
    const auto chunks=left.record_ordered(right,phase,encoders,*target);
    measure_world=false;capture_indirect_calls=nullptr;
    need(chunks>1 && chunks<=encoders.size(),"telemetry fixture configured multiple submitted sample encoders");
    const auto submitted=std::span(encoders).first(chunks);
    const auto work=verify_indirect_commands(calls,submitted,target->color(),target->depth(),scene.layers);
    fence();
    scene.report("sample",left.picture,right.picture,phase,chunks,work);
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
    std::printf("WORLD_POOLED counted=%u meshes=7 raster_api_calls=%u indirect_api_calls=%u max_indirect_draws=%u\n",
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
void indirect_sections_pixels(bool counted,unsigned instances) {
    initialize(PSMCT24);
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
    for(unsigned i=0;i<instances;++i) {
        auto item=first;
        item.source.instance=0x5200+i;
        const float x=i%37==0 ? 2000.f : float((i%6)*8);
        const float y=float(((i/6)%5)*8),z=float((i%7)*4);
        item.source.model[3]={x,y,z,1};
        auto input=layer;input.x+=x;input.y+=y;input.z+=z;
        queue(item);expected.push_back(input);
        if(i%17!=8)continue;
        auto cutout=leaf;cutout.x+=float((i%6)*8);cutout.y+=y;cutout.z+=z+2;
        auto direct=recipe(cutout,PSMCT24,0x10000+i);
        // Distinct immutable camera uniforms exercise eviction while the
        // matching model translation keeps the independent oracle unchanged.
        const float camera=float(i+1)/4;
        direct.source.model=identity;direct.source.model[3][0]=-camera;
        direct.source.source.camera.view[3][0]=camera;
        queue(direct);expected.push_back(cutout);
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
    std::printf("WORLD_SECTIONS counted=%u instances=%u passes=%u dispatches=%u raster_api_calls=%u record_us=%.3f\n",
        unsigned(counted),instances,world_passes,world_compute_dispatches,world_raster_draws,elapsed);
}

void indirect_retained_pages_pixels(bool counted) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"retained World fixture needs indirect firstInstance");
    g_gpu.world_indirect_count=counted;
    Layer anchor;anchor.x=0;anchor.y=0;anchor.w=6;anchor.h=6;anchor.z=80;anchor.compare=3;
    anchor.color=0x803060b0u;
    auto old=recipe(anchor,PSMCT24,0x6401);old.source.model=identity;
    [[maybe_unused]] const auto retained_old=queue(old);
    Layer tile=anchor;tile.z=100;tile.color=0x80b06030u;
    auto recent=recipe(tile,PSMCT24,0x6500);recent.source.model=identity;
    [[maybe_unused]] std::shared_ptr<const WorldInstance> retained_recent;
    // Populate ordinary persistent owners on successive immutable pages,
    // then keep both publications alive across the submission boundary.
    for(unsigned i=0;i<130;++i) {
        recent.source.instance=0x6500+i;
        recent.source.model[3][0]=i==129 ? 8.f : 2000.f+float(i);
        retained_recent=queue(recent);
    }
    submit(encode());fence();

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
    // Alternate previously submitted poses and new poses at different
    // depths. A lost or overwritten publication changes these pixels.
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
    std::printf("WORLD_RETAINED_PAGES counted=%u pairs=40 passes=%u dispatches=%u raster_api_calls=%u\n",
        unsigned(counted),world_passes,world_compute_dispatches,world_raster_draws);
}

void indirect_sections_pixels() {
    const bool counted=g_gpu.world_indirect_count;
    for (const auto instances:{300u,2200u}) {
        indirect_sections_pixels(false,instances);
        if(counted)indirect_sections_pixels(true,instances);
    }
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
    const auto run=[&](std::span<const Layer> layers,unsigned format,
                       bool joined,const char *label) {
        initialize(format);
        std::vector<Recipe> draws;
        for (unsigned i=0;i<layers.size();++i) {
            auto draw=recipe(layers[i],format,i+1);
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
            mesh->count=layers[i].upper_left_triangle ? 3 : 6;
            draw.source.geometry=std::move(mesh);
            draws.push_back(std::move(draw));
        }
        if (joined) {
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*draws[1].source.geometry);
            for (const auto &draw:std::span(draws).subspan(2)) {
                std::copy_n(draw.source.geometry->vertices.begin(),draw.source.geometry->count,
                            mesh->vertices.begin()+mesh->count);
                mesh->count+=draw.source.geometry->count;
            }
            draws[1].source.geometry=std::move(mesh);
            draws.resize(2);
        }
        oracle(render(draws),layers,format,label,3);
    };

    for (const unsigned fail:{1u,2u,3u}) {
        const unsigned format=fail==3 ? PSMCT32 : PSMCT24;
        const bool dual_source=g_gpu.pc_dual_source;
        if(fail==3)g_gpu.pc_dual_source=false;

        // A pre-existing Z value exercises equal and strict greater depth
        // tests even when the subsequent coverage run cannot write depth.
        Layer base;base.z=160;base.color=0x5a4a6821u;
        std::array<Layer,4> triangles{};
        for (auto &layer:triangles) {
            layer.blend=Blend::over;
            layer.alpha_test=true;layer.alpha_fail=fail;layer.compare=3;
            layer.upper_left_triangle=true;
            layer.zwrite=fail!=3;
            if (fail==2) {layer.alpha_at_most=true;layer.reference=128;}
        }
        const unsigned first_depth=fail==2 ? 220 : 200;
        const unsigned second_depth=fail==2 ? 200 : 240;
        const unsigned final_depth=fail==3 ? 160 : (fail==2 ? 260 : 240);
        triangles[0].color=fail==2 ? 0xb03060c0u : 0x303060c0u;triangles[0].z=first_depth;
        triangles[1].color=0x60b05020u;triangles[1].z=second_depth;
        triangles[2].color=fail==2 ? 0xc0a0d010u : 0x30a0d010u;triangles[2].z=240;
        triangles[3].color=0x70d050b0u;triangles[3].z=final_depth;
        for (unsigned count : {2u,3u,4u}) {
            std::vector<Layer> layers{base};
            layers.insert(layers.end(),triangles.begin(),triangles.begin()+count);
            const auto *label=fail==1 ? "overlapping FB_ONLY coverage" :
                fail==2 ? "overlapping ZB_ONLY coverage" :
                          "overlapping RGB_ONLY with independent alpha and read-only depth";
            for (const bool joined:{false,true}) run(layers,format,joined,label);
        }
        if(fail==3) {
            Layer textured=triangles[0];
            textured.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5108ull;
            textured.texels={0x202060a0u,0x80608240u,0x40b0604cu,0x10a04018u};
            textured.linear=true;
            auto overlapping=textured;overlapping.upper_left_triangle=true;overlapping.x+=4;
            const std::array layers{base,textured,overlapping};
            run(layers,format,false,"linear RGB_ONLY samples alpha before blending and preserves failed alpha");
        }
        g_gpu.pc_dual_source=dual_source;
    }
    std::puts("PASS PC coverage: fragmented and joined FB_ONLY/ZB_ONLY/RGB_ONLY geometry preserve ordered RGBA and strict D32.");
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
