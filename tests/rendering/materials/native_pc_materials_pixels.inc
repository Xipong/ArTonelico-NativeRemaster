// Independent PC material oracle. The source receiver builds every material;
// expected pixels use coverage, attachment depth and ordinary blend equations.
// Feedback cases also read the R32 plane when it is a separate observable result.
namespace pc_material_test {
using namespace live;
constexpr unsigned width=64,height=48,background=0x9a493721u;
constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
enum class Blend { replace, over, add, reverse, reverse_over, difference };
enum class AlphaTest : unsigned { never,always,less,at_most,equal,at_least,greater,not_equal };
struct Layer {
    float x=8,y=4,w=48,h=40,z=100,dx=0;
    unsigned color=0x80684828u;
    Blend blend=Blend::replace;
    unsigned alpha_fail=0,reference=64,compare=2;
    bool alpha_test=false,zwrite=true;
    AlphaTest alpha_compare=AlphaTest::at_least;
    std::array<unsigned,4> texels{};
    std::uint64_t image{};
    bool linear{}, upper_left_triangle{};
};
struct Pixels {
    std::vector<unsigned> color;
    std::vector<float> depth;
    std::vector<unsigned> exact;
    bool operator==(const Pixels &) const = default;
};
struct Recipe {
    Layer layer;
    State state;
    scene_source::WorldDraw source;
};

At1VkSubmissionIndex last_submission{};
void submit(At1VkEncoder encoder) {
    flush_world_parameters();
    const auto command=draw_trace::finish(encoder);
    need(command,"finish PC material frame");
    const auto receipt=hw::take_scene_prefix_receipt();
    last_submission=at1VkSubmit(g_device,1,&command);
    need(last_submission!=0,"submit PC material frame");
    if(receipt)receipt->store(true,std::memory_order_release);
    if(tail_trace::range().first)draw_trace::pending().submit(g_device,last_submission,std::span(&command,1));
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    hw::scene_submitted();
}
void fence() {
    need(last_submission && at1VkDevicePoll(g_device,true,&last_submission),"PC material submission completed");
}
void clear(At1VkEncoder encoder,live::Gen &target,unsigned color=background,unsigned z16=0) {
    std::array<At1VkRenderPassColorAttachment,2> colors{
        At1VkRenderPassColorAttachment{},At1VkRenderPassColorAttachment{}};
    colors[0].view=target.color;
    colors[0].clearValue={double(color&255u)/255.,double((color>>8)&255u)/255.,
        double((color>>16)&255u)/255.,double(color>>24)/255.};
    unsigned count=1;
    // Clear the existing integer attachment alongside the scene's native depth.
    if(target.depth_owner->integer) {
        colors[count].view=target.depth_owner->integer;
        colors[count++].clearValue.uint32[0]=z16;
    }
    for(auto &attachment:std::span(colors).first(count)) {
        attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
    }
    auto depth=At1VkRenderPassDepthStencilAttachment{};
    depth.view=target.depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
    depth.depthClearValue=double(z16)/16777216.0;
    auto desc=At1VkRenderPassDescriptor{};
    desc.colorAttachments=colors.data();desc.colorAttachmentCount=count;desc.depthStencilAttachment=&depth;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
    need(pass,"clear PC material target");
    at1VkRenderPassEnd(pass);
    target.depth_owner->native_clear();
}
Pixels read(At1VkEncoder encoder,At1VkTexture color,At1VkTexture depth,
            unsigned w=width,unsigned h=height,At1VkTexture exact=nullptr) {
    const auto bytes=std::uint64_t(w)*h*4;
    const unsigned planes=exact ? 3 : 2;
    const vulkan_test::Readback buffer(g_device,planes*bytes);
    const std::array textures{color,depth,exact};
    copy_planes(encoder,buffer.get(),std::span(textures).first(planes),w,h,1);
    submit(encoder);
    std::vector<unsigned> words(w*h*planes);
    need(buffer.read(bytes*planes,words.data(),last_submission),"read PC RGBA and attachment depth");
    Pixels pixels;pixels.color.assign(words.begin(),words.begin()+w*h);pixels.depth.resize(w*h);
    for(unsigned i=0;i<w*h;++i)pixels.depth[i]=std::bit_cast<float>(words[w*h+i]);
    if(exact)pixels.exact.assign(words.begin()+2*w*h,words.end());
    return pixels;
}
void initialize(unsigned format,unsigned physical_w=width,unsigned physical_h=height,unsigned depth_format=0x31u) {
    gpu::wait_idle();hw::scene_reset(true);
    hw::scene_extent(physical_w,physical_h,width,height);
    auto initial=gpu::state(0,format,width,height);
    initial.ctx[0].zbuf=std::uint64_t(depth_format&15u)<<24; // source-authored depth format
    initialize_fixture_target(initial);
    // Let the surface owner perform its cold initialization before the
    // fixture clears the known background for the measured source recipe.
    hw::scene_prepare();
    const auto encoder=at1VkBeginEncoding(g_device);
    hw::scene_encode(encoder,~0u);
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
    source.billboard=camera.axes;source.anchor={0,0,0,1};
    source.prim=3u|8u|(layer.blend==Blend::replace?0u:64u)|(layer.image?16u:0u);
    result.state.prim=source.prim;
    auto &state=result.state.ctx[0];
    state.zbuf=(std::uint64_t(depth_format&15u)<<24)|(layer.zwrite?0:1ull<<32);
    state.test=(1u<<16)|(std::uint64_t(layer.compare)<<17);
    if(layer.alpha_test)
        state.test|=1u|(unsigned(layer.alpha_compare)<<1)|(layer.reference<<4)|(layer.alpha_fail<<12);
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
// Encoding the source now publishes World work, not pixels. An explicit
// read through the production surface API orders rasterization, even when
// the fixture observes indirect commands before submitting the encoder.
void request_pc_readback() {
    need(bool(hw::scene_read_surface(SC.target().gen->color_resource)),
         "request materialization of the authored color/depth surface");
}

void clear_retained_fixture(live::Gen &target,unsigned clear_color) {
    // Match the fixture's explicit attachment clear in the owner's
    // composition. In particular don't replay the last test's World
    // objects over this new background on the next read.
    if(target.motion && !target.motion->actions.empty()) {
        LOp opening{};opening.picture_layout=target.motion->layout_generation;
        opening.motion_clear=std::array<std::uint8_t,4>{
            std::uint8_t(clear_color),std::uint8_t(clear_color>>8),
            std::uint8_t(clear_color>>16),std::uint8_t(clear_color>>24)};
        motion_begin_native(target,opening);
        target.pending_visual.reset();target.discard_deferred();
    }
}

At1VkEncoder encode(bool clear_target=true,unsigned clear_color=background,bool resolve_pixels=true) {
    if(resolve_pixels)request_pc_readback();
    hw::scene_prepare();
    auto encoder=at1VkBeginEncoding(g_device);
    if(clear_target) {
        clear(encoder,*SC.target().gen,clear_color);
        clear_retained_fixture(*SC.target().gen,clear_color);
    }
    hw::scene_encode(encoder,~0u);
    return encoder;
}
Pixels read_exact_planes(At1VkEncoder encoder, live::Gen &target, unsigned w=width, unsigned h=height) {
    target.depth_owner->ensure_integer(encoder,w,h,target.depth);
    return read(encoder,target.color,target.depth,w,h,target.depth_owner->integer);
}

Pixels render(const std::vector<Recipe> &recipes) {
    for (const auto &item:recipes) gpu::draw_world_geometry(item.state,item.source);
    const auto encoder=encode();
    return read(encoder,SC.target().gen->color,SC.target().gen->depth);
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
unsigned compose_component(unsigned source,unsigned destination,unsigned alpha,Blend blend) {
    constexpr long unit=128;
    const auto s=long(source),d=long(destination),a=long(alpha);
    long numerator=s*unit;
    switch(blend) {
    case Blend::over: numerator=d*unit+(s-d)*a; break;
    case Blend::add: numerator=d*unit+s*a; break;
    case Blend::reverse: numerator=d*unit-s*a; break;
    case Blend::reverse_over: numerator=s*unit+(d-s)*a; break;
    case Blend::difference: numerator=(s-d)*a; break;
    case Blend::replace: break;
    }
    return unsigned(std::clamp((numerator+unit/2)/unit,0l,255l));
}

unsigned compose(unsigned destination,unsigned source,Blend blend,unsigned format) {
    unsigned result=format==PSMCT24 ? destination&0xff000000u : source&0xff000000u;
    for(unsigned channel=0;channel<3;++channel) {
        const auto shift=channel*8;
        result|=compose_component((source>>shift)&255u,(destination>>shift)&255u,source>>24,blend)<<shift;
    }
    return result;
}

bool authored_alpha_test(AlphaTest test,unsigned alpha,unsigned reference) {
    using A=AlphaTest;
    switch(test) {
    case A::never:return false;
    case A::always:return true;
    case A::less:return alpha<reference;
    case A::at_most:return alpha<=reference;
    case A::equal:return alpha==reference;
    case A::at_least:return alpha>=reference;
    case A::greater:return alpha>reference;
    case A::not_equal:return alpha!=reference;
    }
    throw std::invalid_argument("unrecognized alpha test in World fixture");
}

constexpr float depth_unit=1.f/(1u<<24);
struct ReferenceSample {
    unsigned color=background;
    float z{};
    bool interpolated{};
};

ReferenceSample reference_pixel(std::span<const Layer> layers,unsigned format,float px,float py) {
    ReferenceSample pixel;
    for(const auto &layer:layers) {
        if(px<layer.x || px>=layer.x+layer.w || py<layer.y || py>=layer.y+layer.h)continue;
        if(layer.upper_left_triangle && (px-layer.x)/layer.w+(py-layer.y)/layer.h>=1)continue;
        const float next=std::floor(layer.z+(px-layer.x)*layer.dx/layer.w);
        if(layer.compare==0 || (layer.compare==2 && next<pixel.z) || (layer.compare==3 && next<=pixel.z))continue;
        const auto source=shade(layer,px,py);
        const bool passes=!layer.alpha_test || authored_alpha_test(layer.alpha_compare,source>>24,layer.reference);
        if(passes || layer.alpha_fail==1)pixel.color=compose(pixel.color,source,layer.blend,format);
        else if(layer.alpha_fail==3) {
            // RGB_ONLY changes color without modifying stored alpha or Z.
            pixel.color=(pixel.color&0xff000000u)|(compose(pixel.color,source,layer.blend,format)&0xffffffu);
        }
        if(layer.zwrite && (passes || layer.alpha_fail==2)) {
            pixel.z=next;
            pixel.interpolated=layer.dx!=0;
        }
    }
    return pixel;
}

void oracle(const Pixels &actual,std::span<const Layer> layers,unsigned format,const char *label,
        unsigned tolerance=1,float shift_x=0,bool raw_depth=false) {
    if(raw_depth)need(actual.exact.size()==width*height,"missing raw depth plane");
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto expected=reference_pixel(layers,format,x+.5f-shift_x,y+.5f);
        const auto at=y*width+x;
        bool correct=true;
        for(unsigned channel=0;channel<4;++channel) {
            const auto a=int((actual.color[at]>>(8*channel))&255u),b=int((expected.color>>(8*channel))&255u);
            correct &= unsigned(std::abs(a-b))<=(channel==3?0:tolerance);
        }
        // Only a sloped triangle needs a one-code allowance for interpolated Z.
        const auto z=expected.z*depth_unit;
        correct &= std::abs(actual.depth[at]-z)<=(expected.interpolated ? depth_unit : 0.f);
        if(raw_depth)correct &= actual.exact[at]==unsigned(expected.z);
        if(!correct) {
            if(raw_depth)std::cerr<<"R32="<<actual.exact[at]<<" expected="<<unsigned(expected.z)<<' ';
            std::cerr<<label<<" pixel "<<x<<','<<y<<" got="<<std::hex<<actual.color[at]
                <<" expected="<<expected.color<<std::dec<<" depth="<<actual.depth[at]<<" expected="<<z<<'\n';
            throw std::runtime_error("PC material differs from independent attachment oracle");
        }
    }
}
void run(const std::vector<Layer> &layers,unsigned format,const char *label,unsigned tolerance=1) {
    initialize(format);std::vector<Recipe> recipes;
    for(unsigned i=0;i<layers.size();++i)recipes.push_back(recipe(layers[i],format,i+1));
    oracle(render(recipes),layers,format,label,tolerance);
}

void limited_device_pixels() {
    initialize(PSMCT24);
    Layer layer;layer.x=4;layer.y=4;layer.w=24;layer.h=24;layer.z=100;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5102ull;
    layer.texels.fill(0x40735129u);layer.blend=Blend::over;
    const auto shared=recipe(layer,PSMCT24,1);
    std::vector<Recipe> recipes;
    std::vector<Layer> expected;
    for(unsigned i=0;i<4;++i) {
        auto item=shared;
        item.source.instance=i+1;
        item.source.model[3]={float(i*6),0,i==2 ? -20.f : float(i*7),1};
        auto placed=layer;placed.x+=item.source.model[3][0];placed.z+=item.source.model[3][2];
        recipes.push_back(std::move(item));expected.push_back(placed);
    }
    const auto pixels=render(recipes);
    oracle(pixels,expected,PSMCT24,"limited device preserves ordered textured color and depth",3);
    std::puts("PASS limited World device: startup, textured overlap and D32 depth match the independent oracle.");
}

// Inspect the standard non-indexed GPU indirect ABI at the Vulkan boundary.
struct IndirectWork { unsigned draws{},instances{},direct_calls{},api_calls{},counted_calls{},backend_calls{}; };

IndirectWork verify_indirect_commands(std::span<const IndirectCall> calls,
        std::span<const At1VkEncoder> encoders,At1VkTexture color,At1VkTexture depth,
        std::span<const Layer> expected) {
    need(!calls.empty(),"fixture executed the GPU indirect path");
    constexpr unsigned draw_words=4;
    std::size_t n_words=0;
    for(const auto &call:calls)n_words+=draw_words*call.capacity+bool(call.counts);
    const vulkan_test::Readback output(g_device,n_words*sizeof(std::uint32_t));
    std::size_t cursor=0;
    for(const auto &call:calls) {
        const auto bytes=draw_words*call.capacity*sizeof(std::uint32_t);
        at1VkEncoderCopyBufferToBuffer(call.encoder,call.arguments,call.offset,output.get(),cursor,bytes);
        cursor+=bytes;
        if(call.counts) {
            at1VkEncoderCopyBufferToBuffer(call.encoder,call.counts,call.count_offset,output.get(),cursor,sizeof(std::uint32_t));
            cursor+=sizeof(std::uint32_t);
        }
    }
    for(const auto encoder:encoders.first(encoders.size()-1))submit(encoder);
    oracle(read(encoders.back(),color,depth),expected,PSMCT24,
        "indirect textured instances preserve coverage and composition order",3);
    std::vector<std::uint32_t> words(n_words);
    need(output.read(words.size()*sizeof(words[0]),words.data(),last_submission),"read executed GPU arguments");
    IndirectWork result;
    result.api_calls=calls.size();
    result.direct_calls=world_raster_draws-result.api_calls;
    cursor=0;
    for(const auto &call:calls) {
        result.counted_calls+=bool(call.counts);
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
    return verify_indirect_commands(calls,std::span(&encoder,1),SC.target().gen->color,SC.target().gen->depth,expected);
}

constexpr float offscreen_x=2.f*width;

Layer translated(Layer layer,const scene_source::Vector &translation) {
    layer.x+=translation[0];
    layer.y+=translation[1];
    layer.z+=translation[2];
    return layer;
}

void indirect_pixels(bool counted) {
    const auto run=[&](bool cull_one,bool homogeneous=false) {
        initialize(PSMCT24);
        need(at1VkDeviceHasFeature(g_device,At1VkFeatureName_IndirectFirstInstance),
            "indirect firstInstance capability required by this fixture");
        g_gpu.world_indirect_count=counted;
        Layer layer;layer.x=4;layer.y=4;layer.w=24;layer.h=24;layer.z=100;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5101ull;
        layer.texels.fill(0x40735129u);layer.blend=Blend::over;
        auto narrow=layer;narrow.h=18;narrow.w=18;
        auto other=layer;
        other.image=layer.image+1;other.texels.fill(0x804060b0u);
        auto wide=recipe(layer,PSMCT24,1);
        auto narrow_mesh=recipe(narrow,PSMCT24,2);
        if(homogeneous) for(auto *item:{&wide,&narrow_mesh}) {
            // Scaling XYZW equally preserves coverage and disqualifies
            // bounds projected with a constant homogeneous coordinate.
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item->source.geometry);
            if(item==&narrow_mesh) {
                // A distinct vertex range in the same material bucket
                // still requires distinct authored commands.
                mesh->count=3;
                item->layer.upper_left_triangle=true;
            }
            for(auto &vertex:mesh->vertices | std::views::take(mesh->count))
                for(float &value:vertex.local) value*=2.0f;
            item->source.geometry=std::move(mesh);
        }
        auto second_texture=recipe(other,PSMCT24,3);
        second_texture.source.geometry=wide.source.geometry;
        second_texture.source.resource=wide.source.resource;
        // The middle mesh and the new texture each separate neighboring
        // draws. Blending over the same pixels makes their order observable.
        struct Placement { const Recipe &recipe; float x,z; };
        const std::array placements{
            Placement{wide,0,0}, Placement{wide,cull_one ? offscreen_x : 8.f,7},
            Placement{wide,12,-20}, Placement{wide,4,50},
            Placement{narrow_mesh,8,54}, Placement{wide,2,60}, Placement{second_texture,12,73},
        };
        std::vector<Layer> expected;
        unsigned visible=0;
        for (const auto &placement:placements) {
            auto item=placement.recipe;
            item.source.instance=expected.size()+1;
            item.source.model[3]={placement.x,0,placement.z,1};
            const auto input=translated(item.layer,item.source.model[3]);
            expected.push_back(input);
            visible+=input.x<width;
            queue(item);
        }
        world_compute_dispatches=world_visibility_dispatches=0;
        const auto work=verify_indirect(expected);
        need(world_compute_dispatches==unsigned(!homogeneous) && world_visibility_dispatches==world_compute_dispatches,
             "only cullable ranges need a visibility dispatch");
        need(work.counted_calls==(counted ? work.api_calls : 0u),"fixture used the requested indirect API");
        need(work.instances==visible,"GPU culling keeps every visible instance and omits the offscreen instance");
        // The independent pixel oracle inside verify_indirect checks order,
        // regardless of how the visible instances are grouped.
    };
    run(false);
    run(true);
    run(false,true);

    // Four-corner, world-space Field fans already have exact raster clipping.
    // Repeated ranges exercise instancing; a hidden copy must not leak RGB
    // or depth, and a nearer layer must still cover the earlier one.
    initialize(PSMCT24);
    g_gpu.world_indirect_count=counted;
    {
        Layer tile;tile.x=3;tile.y=4;tile.w=20;tile.h=20;tile.z=100;
        tile.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5104ull;
        tile.texels.fill(0x40735129u);tile.blend=Blend::over;
        auto fan=recipe(tile,PSMCT24,14);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*fan.source.geometry);
        mesh->count=4;mesh->topology=scene_source::WorldTopology::fan;
        mesh->vertices[3]=mesh->vertices[2];mesh->vertices[2]=mesh->vertices[4];
        fan.source.geometry=mesh;
        std::vector<Layer> expected;
        for(float x:{0.f,offscreen_x,7.f,-10.f}) {
            ++fan.source.instance;
            fan.source.model[3]={x,0,float(expected.size()*5),1};
            expected.push_back(translated(tile,fan.source.model[3]));
            queue(fan);
        }
        world_visibility_dispatches=0;
        measure_world=true;
        const auto encoder=encode();
        measure_world=false;
        oracle(read_exact_planes(encoder,*SC.target().gen),expected,PSMCT24,
            "standalone Field fans preserve ordered pixels and both depth planes",3,0,true);
        need(!world_visibility_dispatches,"standalone Field fans do not need visibility compute");
    }

    // Independent visibility classes share one ordered output. A fixed
    // homogeneous mesh must not enter compute just because an adjacent
    // affine mesh needs visibility. Overlap makes any reordering observable.
    initialize(PSMCT24);
    g_gpu.world_indirect_count=counted;
    Layer layer;layer.x=4;layer.y=4;layer.w=24;layer.h=24;layer.z=100;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5103ull;
    layer.texels.fill(0x40735129u);layer.blend=Blend::over;
    auto dynamic=recipe(layer,PSMCT24,11);
    auto fixed=recipe(layer,PSMCT24,12);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*fixed.source.geometry);
    for(auto &vertex:mesh->vertices | std::views::take(mesh->count))
        for(float &value:vertex.local)value*=2.0f;
    fixed.source.geometry=std::move(mesh);
    std::vector<Layer> mixed;
    std::shared_ptr<const WorldInstance> affine;
    for(unsigned i=0;i<6;++i) {
        auto item=i%2 ? fixed : dynamic;
        item.source.instance=20+i;
        item.source.model[3]={i==2 ? offscreen_x : float(i*2),0,float(i*5),1};
        mixed.push_back(translated(item.layer,item.source.model[3]));
        const auto instance=queue(item);
        if(!i)affine=instance;
    }
    world_visibility_dispatches=world_compute_dispatches=0;
    measure_world=true;
    const auto encoder=encode();
    measure_world=false;
    need(world_visibility_dispatches==1 && world_compute_dispatches==1,
         "only the dynamic visibility block dispatches compute");
    oracle(read(encoder,SC.target().gen->color,SC.target().gen->depth),mixed,PSMCT24,
         "mixed fixed and dynamic rosters preserve ordered pixels and depth",3);
    // Distinct camera pages consume every block without filling a single
    // roster. The last fixed block must then accept cullable candidates on
    // the same page. Use the real material, pose and mesh of the first quad.
    auto &target=*SC.target().gen;
    const auto replay=at1VkBeginEncoding(g_device);
    {
        const auto &source=affine->source.object;
        SceneRenderPass warm;
        SceneBindings bindings;
        VisualWorldUploads uploads(g_device,replay,0);
        need(record_world_instance(replay,warm,bindings,*affine,{source,source,source.source.camera},
            target,target.color,target.depth,false,affine->program_state(),uploads) && warm.finish() && uploads.finish(),
            "prepare the affine World paint for a saturated visibility batch");
    }
    const auto &prepared=affine->preparation(false).prepared_native;
    need(prepared && prepared->ready && prepared->paint.indirect && prepared->paint.cull,
        "the retained affine quad admits GPU visibility");
    auto paint=prepared->paint;
    const std::array<scene_source::Vector,4> shifts{{
        {offscreen_x,0,0,1},{4,0,5,1},{8,0,10,1},{12,0,15,1}}};
    std::array<WorldRasterCameraUniform,shifts.size()> cameras{};
    for(unsigned i=0;i<cameras.size();++i) {
        cameras[i].source={identity,identity};
        cameras[i].source.view[3]=shifts[i];
    }
    clear(replay,target);
    SceneRenderPass saturated;
    const WorldAttachments attachments{target.color,nullptr,target.depth};
    paint.cull=false;
    for(unsigned i=0;i<world_indirect_block_limit;++i) {
        const auto page=ps2::renderer::gpu::resident_scene_buffer(g_device,std::as_bytes(std::span(cameras)),
            At1VkBufferUsage_Storage,at1VkText("saturated World camera page"));
        paint.camera_page=page.get();
        paint.camera_offset=i+1==world_indirect_block_limit ? sizeof(cameras[0]) : 0;
        need(saturated.record(replay,attachments,paint),"fill one fixed camera block");
    }
    // Hidden fixed instances survive GPU preparation. The two hidden
    // dynamic ones must disappear. Increasing Z makes reordering visible
    // in the number of blended layers, even with one shared material.
    for(const auto &[camera,cull]:std::array{std::pair{0u,true},std::pair{2u,true},
            std::pair{0u,false},std::pair{0u,true},std::pair{3u,false}}) {
        paint.camera_offset=camera*sizeof(cameras[0]);
        paint.cull=cull;
        need(saturated.record(replay,attachments,paint),"record a mixed visibility candidate under pressure");
    }
    std::vector<IndirectCall> calls;
    capture_indirect_calls=&calls;
    world_raster_draws=world_compute_dispatches=world_visibility_dispatches=0;
    measure_world=true;
    const auto complete=saturated.finish();
    measure_world=false;
    capture_indirect_calls=nullptr;
    need(complete && world_compute_dispatches==1 && world_visibility_dispatches==1 &&
         saturated.indirect_candidates==6 && saturated.native_draws==world_indirect_block_limit-1,
         "only the saturated mixed block dispatches visibility");
    const std::array visible_layers{translated(layer,shifts[1]),translated(layer,shifts[2]),translated(layer,shifts[3])};
    const auto work=verify_indirect_commands(calls,std::span(&replay,1),target.color,target.depth,visible_layers);
    need(work.api_calls==1 && work.draws==1 && work.instances==4 && work.counted_calls==unsigned(counted),
         "the GPU retains all fixed instances and only visible dynamic instances in the mixed block");
    std::printf("PASS World %s indirect preserves ordered color/depth and the surviving instances.\n",
        counted ? "counted" : "fixed-length");
}

// A fixture authors its interpolation inputs explicitly. Only object/camera
// coefficients cross these keys; a completed image is never a scene input.
struct VisualFixturePhase {
    std::int64_t offset_ns, span_ns; // dimensionless rational chosen by the oracle
    double alpha() const { return double(offset_ns)/double(span_ns); }
};
constexpr std::int64_t visual_fixture_period=16'666'668;
std::int64_t fixture_time(VisualFixturePhase phase) {
    return phase.offset_ns*visual_fixture_period/phase.span_ns;
}
void fixture_curve(OwnedScene &scene,const OwnedScene &next) {
    for(auto &action:scene.actions) {
        auto *world=std::get_if<OwnedScene::World>(&action);
        if(!world)continue;
        const auto &a=world->object->source.object;
        const auto match=std::find_if(next.actions.begin(),next.actions.end(),[&](const auto &candidate) {
            const auto *other=std::get_if<OwnedScene::World>(&candidate);
            return other && other->object->source.object.instance==a.instance &&
                   other->object->source.object.lifetime==a.lifetime;
        });
        if(match==next.actions.end())continue;
        auto node=std::make_shared<WorldInstance>(*world->object);
        auto &draw=node->source.object;
        const auto &b=std::get<OwnedScene::World>(*match).object->source.object;
        constexpr scene_source::VisualTime left{1,0},right{1,visual_fixture_period};
        visual_state::ObjectOwner object;
        object.publish(a,left);
        const auto curve=object.publish(b,right);
        auto camera0=a.source.camera,camera1=b.source.camera;
        camera0.time=left;camera1.time=right;
        draw.visual=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
            right,curve,{},std::make_shared<const visual_state::CameraCurve>(camera0,camera1,false)});
        reset_world_preparation(*node);
        world->object=std::move(node);
    }
    scene.geometry_current=false;
}
bool fixture_record(const OwnedScene &first,const OwnedScene &last,VisualFixturePhase phase,
                    At1VkEncoder encoder,const ::at1::vulkan_scene::VisualTarget &target) {
    auto authored=first;
    fixture_curve(authored,last);
    return authored.record_at(fixture_time(phase),encoder,target);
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

    void report(const char *route,unsigned frame,unsigned next,VisualFixturePhase sample,
                unsigned submissions,const IndirectWork &work) const {
        need(submissions && work.direct_calls && work.api_calls && work.draws && work.instances,
             "telemetry fixture needs a submission with direct and executed indirect work");
        std::cout<<"[draw-frame-witness] route="<<route<<" source="<<frame<<" next="<<next
                 <<" sample_offset="<<sample.offset_ns<<" sample_span="<<sample.span_ns
                 <<" submissions="<<submissions<<" source_objects="<<layers.size()<<" visible_objects="<<visible_objects
                 <<" direct_draw_calls="<<work.direct_calls<<" indirect_api_calls="<<work.api_calls
                 <<" indirect_backend_calls="<<work.backend_calls<<" indirect_draws="<<work.draws
                 <<" indirect_visible="<<work.instances<<'\n';
    }
};

void draw_frame_telemetry(unsigned frame_id,bool physical) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"telemetry fixture needs GPU indirect firstInstance");
    g_gpu.world_indirect_count=false;
    need(tail_trace::includes(frame_id),"source telemetry fixture needs a selected trace range");
    DrawSceneWitness scene;
    bool first=true;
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
        // Both independently encoded source regions feed a single
        // visual recording; neither submits a speculative raster pass.
        submit(encode(first,background,false));
        first=false;
    }
    const auto selected=hw::scene_picture({fixture_color,width,height,frame_id},true);
    need(selected.width==width && selected.height==height,"select the authored telemetry picture");
    const auto source=hw::scene_seal_texture();
    need(bool(source),"seal the authored telemetry picture");
    submit(encode(false,background,false));
    const auto layout=authored_scene::layout.load();
    constexpr std::int64_t time=0;
    const auto visual=hw::take_visual_scene(frame_id,layout,time);
    need(visual && visual->scene,"consume the sealed visual telemetry publication");
    const auto output=make_gen(width,height,width,height);
    const auto target=::at1::vulkan_scene::VisualTarget::retain({layout,width,height},output->id,
        output->color,output->depth,0xffffffu);
    need(bool(target),"retain telemetry output target");
    const auto encoder=at1VkBeginEncoding(g_device);
    std::vector<IndirectCall> calls;
    capture_indirect_calls=&calls;
    world_raster_draws=0;measure_world=true;
    const auto recorded=[&] {
        if (!physical) return visual->scene->record_at(time,encoder,*target);
        auto bank=dynamic_cast<const OwnedScene &>(*visual->scene);
        bank.picture=0;
        const auto source=draw_trace::open("source",frame_id);
        const draw_trace::Current draw_scope(source);
        return bank.record(time,encoder,*target,output.get());
    }();
    measure_world=false;capture_indirect_calls=nullptr;
    need(recorded,"record the authored telemetry scene");
    const auto work=verify_indirect_commands(calls,std::span(&encoder,1),target->color(),target->depth(),scene.layers);
    fence();
    scene.report(physical ? "physical" : "visual",frame_id,0,{time,0},1,work);
}

void draw_sample_telemetry(unsigned frame_id) {
    initialize(PSMCT24);
    need(g_gpu.world_indirect,"sample telemetry fixture needs GPU indirect firstInstance");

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
    constexpr VisualFixturePhase phase{1,2};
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
    auto &left=*staging->motion;left.picture=frame_id;
    auto right=left;right.picture=frame_id+1;
    need(tail_trace::includes(left.picture) || tail_trace::includes(right.picture),
         "sample telemetry fixture needs a selected trace range");
    const auto publish_turn=[&](OwnedScene &turn,unsigned shift) {
        for(auto item:recipes) {
            item.source.frame=turn.picture;
            item.source.source.camera.sample=turn.picture;
            item.source.model[3][0]+=shift;
            const auto node=queue(item);

            turn.actions.emplace_back(node);
        }
        submit(encode());
    };
    publish_turn(left,before);publish_turn(right,after);

    const auto target=::at1::vulkan_scene::VisualTarget::retain({0x504357,width,height},0x504357,
        staging->color,staging->depth,0xffffffu);
    need(bool(target),"retain telemetry sample target");
    fixture_curve(left,right);
    const auto encoder=at1VkBeginEncoding(g_device);
    std::vector<IndirectCall> calls;
    capture_indirect_calls=&calls;
    world_raster_draws=0;measure_world=true;
    const auto recorded=left.record_at(fixture_time(phase),encoder,*target);
    measure_world=false;capture_indirect_calls=nullptr;
    need(recorded,"record one authored visual scene");
    const auto work=verify_indirect_commands(calls,std::span(&encoder,1),target->color(),target->depth(),scene.layers);
    fence();
    scene.report("visual",left.picture,0,{fixture_time(phase),0},1,work);
}

// Every publication has its own geometry. Nonzero local/vertex offsets,
// multiple primitive records, a culled hole and retained old publications
// must preserve their authored pixels when the shared pages roll over.
void start_world_capture() {
    LOp opening{};opening.picture_layout=authored_scene::layout.load();
    opening.motion_clear=std::array<std::uint8_t,4>{background&255u,(background>>8)&255u,
        (background>>16)&255u,background>>24};
    motion_begin_native(*SC.target().gen,opening);
}

std::shared_ptr<OwnedScene> take_world_capture(unsigned picture) {
    need(bool(SC.target().gen->motion),"source encoder retained the original World frame");
    // Keep an independent publication for the readback oracle; stealing the
    // scene would leave the live surface with a history but no owner.
    auto frame=std::make_shared<OwnedScene>(*SC.target().gen->motion);
    frame->picture=picture;
    return frame;
}

void pooled_geometry_pixels() {
    initialize(PSMCT24);

    start_world_capture();

    using Topology=scene_source::WorldTopology;
    constexpr std::array topologies{
        Topology::triangles,Topology::strip,Topology::fan,Topology::rectangle,Topology::points,Topology::lines,
    };
    constexpr unsigned first_resource=0x6800;
    std::vector<Layer> expected;
    Recipe first;
    for (unsigned i=0;i<topologies.size();++i) {
        Layer layer;layer.x=3+20*(i%3);layer.y=4+20*(i/3);layer.w=12;layer.h=12;
        layer.z=100+i*4;layer.color=0x80306040u+i*0x00050403u;
        auto item=recipe(layer,PSMCT24,first_resource+i);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        mesh->topology=topologies[i];
        const auto vertex=[&](unsigned at,float x,float y) {
            mesh->vertices[at].local={x,y,layer.z,1};mesh->vertices[at].rgba=layer.color;
        };
        switch (mesh->topology) {
        case Topology::strip:
        case Topology::fan: {
            const bool strip=mesh->topology==Topology::strip;
            mesh->count=4;
            vertex(0,layer.x,layer.y);
            vertex(1,layer.x+layer.w,layer.y);
            vertex(2,strip ? layer.x : layer.x+layer.w,layer.y+layer.h);
            vertex(3,strip ? layer.x+layer.w : layer.x,layer.y+layer.h);
            break;
        }
        case Topology::rectangle:
            // Two adjacent authored rectangles cover the input box once.
            mesh->count=4;
            vertex(0,layer.x,layer.y);
            vertex(1,layer.x+layer.w/2,layer.y+layer.h);
            vertex(2,layer.x+layer.w/2,layer.y);
            vertex(3,layer.x+layer.w,layer.y+layer.h);
            break;
        case Topology::points: {
            const auto point_offset=layer.w/2;
            mesh->count=2;
            vertex(0,layer.x,layer.y);
            vertex(1,layer.x+point_offset,layer.y+point_offset);
            layer.w=layer.h=1;
            auto second=layer;second.x+=point_offset;second.y+=point_offset;
            expected.push_back(second);
            break;
        }
        case Topology::lines:
            // Authored line coverage excludes its terminal endpoint.
            mesh->count=2;
            vertex(0,layer.x,layer.y);
            vertex(1,layer.x+layer.w,layer.y);
            layer.h=1;
            break;
        default: break;
        }
        item.source.prim=(item.source.prim&~7u)|unsigned(mesh->topology);
        item.state.prim=item.source.prim;
        item.source.geometry=std::move(mesh);
        queue(item);expected.push_back(layer);
        if (i==0) first=item;
    }
    oracle(read(encode(),SC.target().gen->color,SC.target().gen->depth),expected,PSMCT24,"resident World geometry topologies");
    const auto frame=take_world_capture(first.source.frame);


    // Repeated publications put memory pressure on the original asset key
    // while the captured source frame retains its original geometry.
    constexpr unsigned transient_revisions=3'000;
    auto revision=first.source.geometry->revision;
    for (unsigned i=0;i<transient_revisions;++i) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*first.source.geometry);
        mesh->revision=++revision;mesh->vertices[0].local[0]+=float(i+1);
        LV.world_resources.get({first.source.lifetime,first.source.resource,mesh->variant},mesh,
            [&] {return resident_mesh(mesh);});
    }
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*first.source.geometry);
    mesh->revision=++revision;
    auto changed=first.layer;changed.color=0x80b06020u;
    for (auto &v:std::span(mesh->vertices).first(mesh->count)) v.rgba=changed.color;
    first.source.geometry=std::move(mesh);++first.source.frame;
    queue(first);
    oracle(read(encode(),SC.target().gen->color,SC.target().gen->depth),std::span(&changed,1),PSMCT24,
        "new geometry revision replaces only the source frame");
    hw::scene_world_retire_range(first_resource,topologies.size());

    const auto staging=make_gen(width,height,width,height);
    const auto target=::at1::vulkan_scene::VisualTarget::retain({frame->layout_generation,width,height},staging->id,
        staging->color,staging->depth,0xffffffu);
    need(bool(target),"retain World geometry replay target");
    const auto sample=at1VkBeginEncoding(g_device);
    need(frame->record_at(0,sample,*target),"sample captured World geometry");
    oracle(read(sample,target->color(),target->depth()),expected,PSMCT24,
        "captured World geometry survives source revisions and owner retirement");
    std::puts("PASS World triangle, strip, fan, rectangle, point and line color/depth survive resource retirement.");
}

void indirect_pixels() {
    const auto production_mode=g_gpu.world_indirect_count;
    indirect_pixels(false);
    if (at1VkDeviceHasFeature(g_device,At1VkFeatureName_MultiDrawIndirectCount)) indirect_pixels(true);
    g_gpu.world_indirect_count=production_mode;
    pooled_geometry_pixels();
}

// Cross parameter-page and command-window boundaries with real source
// records. Mixed coverage stays between identical indirect materials, and
// camera-cache eviction cannot retire a deferred direct draw's binding.
void indirect_sections_pixels(unsigned instances) {
    initialize(PSMCT24);

    Layer layer;layer.x=4;layer.y=4;layer.w=8;layer.h=8;layer.z=100;
    layer.color=0x403060b0u;layer.blend=Blend::over;layer.compare=3;
    auto first=recipe(layer,PSMCT24,0x5200);
    Layer leaf=layer;leaf.alpha_test=true;leaf.alpha_fail=1;
    leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5201ull;
    leaf.texels={0x2060b030u,0x60b03060u,0x2060b030u,0x60b03060u};
    std::vector<Layer> expected;
    for (unsigned i=0;i<instances;++i) {
        auto item=first;
        item.source.instance=first.source.instance+i;
        const float x=float((i%6)*8),y=float(((i/6)%5)*8);
        // Keep later commands visible at the same positions. A dropped tail
        // can no longer hide behind an earlier section's greater depths.
        const float z=float((i+1)*4);
        item.source.model[3]={i%37==0 ? offscreen_x : x,y,z,1};
        queue(item);expected.push_back(translated(layer,item.source.model[3]));
        if (i%17!=8) continue;
        const auto cutout=translated(leaf,{x,y,z+2,1});
        auto direct=recipe(cutout,PSMCT24,first.source.instance+instances+i);
        // A camera-specific uniform changes ownership while the compensating
        // model transform keeps the expected placement in the same cell.
        const float camera=float(i+1)/4;
        direct.source.model[3][0]=-camera;
        direct.source.source.camera.view[3][0]=camera;
        queue(direct);expected.push_back(cutout);
    }
    // The pixel oracle below checks the final planes. Also catch a lost or
    // duplicated draw hidden by a later opaque layer, including across runs.
    const auto inspect=[](const auto &op) -> std::size_t {
        if (!op.world) return 0;
        if constexpr (requires { op.world_count; }) {
            need(op.world_count && op.world_count<=32,"bounded World source run");
            return op.world_count;
        }
        return 1; // comparison fixture built against individual source ops
    };
    std::size_t draws=0;
    for(const auto &op:LV.ops)draws+=inspect(op);
    need(draws==expected.size(),"retain every source layer across command boundaries");
    const auto encoder=encode();
    oracle(read(encoder,SC.target().gen->color,SC.target().gen->depth),expected,PSMCT24,
        "late direct coverage and indirect geometry preserve authored order and depth",3);
}

void indirect_retained_pages_pixels() {
    initialize(PSMCT24);
    Layer anchor;anchor.x=0;anchor.y=0;anchor.w=10;anchor.h=8;anchor.z=80;anchor.compare=2;
    anchor.color=0x403060b0u;anchor.blend=Blend::over;anchor.zwrite=false;
    auto old=recipe(anchor,PSMCT24,0x6401);
    Layer tile=anchor;tile.z=100;tile.color=0x40b06030u;tile.zwrite=true;
    auto recent=recipe(tile,PSMCT24,old.source.instance+1);
    constexpr unsigned pairs=40,pressure_instances=256;
    // Keep an earlier authored pose in use while a long run of distinct
    // transforms exercises allocator rollover.
    const auto retained=queue(old);
    for (unsigned i=0;i<pressure_instances;++i) {
        recent.source.instance=old.source.instance+1+i;
        recent.source.model[3][0]=offscreen_x+float(i);
        queue(recent);
    }
    submit(encode());

    std::vector<Layer> expected;
    ++old.source.frame;
    for (unsigned i=0;i<pairs;++i) {
        queue(old);expected.push_back(anchor);
        auto item=recent;
        item.source.frame=old.source.frame;item.source.instance=recent.source.instance+i+1;
        const float x=i%11==10 ? offscreen_x : float(4*(i%7));
        const float y=float(6*(i/7)),z=float(i);
        item.source.model[3]={x,y,z,1};
        queue(item);expected.push_back(translated(tile,item.source.model[3]));
    }
    // Old and new poses cover some of the same pixels. Moving the old
    // transparent draw across the newly written depth changes the result.
    oracle(read(encode(),SC.target().gen->color,SC.target().gen->depth),expected,PSMCT24,
        "alternating retained/new World poses preserve overlap and depth order",3);
}

void indirect_sections_pixels() {
    for (const auto instances:{300u,2'200u}) indirect_sections_pixels(instances);
    indirect_retained_pages_pixels();
    std::puts("PASS ordered World sections retain coverage, depth, camera leases and culled instances across pages.");
}


// A depth comparison here is bitwise, including signed zero. Some probes
// deliberately do not export R32. Keep that choice explicit at each call.
bool same_d32(const Pixels &a,const Pixels &b) {
    return std::ranges::equal(std::as_bytes(std::span(a.depth)),std::as_bytes(std::span(b.depth)));
}

bool same_color_depth(const Pixels &a,const Pixels &b) {
    return a.color==b.color && same_d32(a,b);
}

bool same_planes(const Pixels &a,const Pixels &b) {
    return same_color_depth(a,b) && a.exact==b.exact;
}

struct PlaneSeed {
    unsigned color,integer;
    float depth;
};

template<class Sample>
void seed_fixture_planes(Sample sample) {
    std::vector<SceneSurfaceValue> values(1);
    auto &seed=values.front();
    seed.color_resource=fixture_color;
    seed.depth_resource=fixture_depth;
    seed.width=seed.logical_w=width;
    seed.height=seed.logical_h=height;
    seed.scale=1;
    seed.color.reserve(width*height);
    seed.integer.reserve(width*height);
    seed.depth.reserve(width*height);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto pixel=sample(x,y);
        seed.color.push_back(pixel.color);
        seed.integer.push_back(pixel.integer);
        seed.depth.push_back(std::bit_cast<unsigned>(pixel.depth*depth_unit));
    }
    scene_restore_surface_values(std::move(values));
}

auto fixture_model(unsigned program,float limit=1000000.f) {
    auto model=std::make_shared<scene_source::WorldModelState>();
    model->program=program;
    model->camera=model->normal=identity;
    model->clip={0,0,0,limit};
    model->color={1,1,1,1};
    return model;
}

// The first recording can use resident geometry. Replay the same source in a
// different recording to certify its prepared route, and compare both images
// before the caller checks them against the independent general program.
template<class Record>
Pixels cold_and_repeated_world(Record record) {
    auto cold=record(false);
    const auto repeated=record(true);
    need(same_planes(cold,repeated),
         "cold and repeated World source preserve exact RGBA8/R32/D32");
    return cold;
}

void stock_model_address_pixels(bool ordered=false) {
    const unsigned format=ordered ? PSMCT24 : PSMCT32,depth_format=ordered ? PSMZ16 : PSMZ24;
    if (ordered && !g_gpu.covered_field_module && !g_gpu.unlit_coverage_interlock) return;
    initialize(format,width,height,depth_format);
    // Program 8 with zero UV scroll and finite integral ST has the same
    // vertices as program 6. It exercises the general model and stock sampler.
    // Cross both triangles with negative ST, repeated periods and region edges.
    for (unsigned filters=ordered ? 2u : 0u;filters<3;++filters) for (unsigned address=0;address<(ordered ? 17u : 16u);++address) {
        const unsigned mu=(address>>2)&3u,mv=address&3u;
        Layer layer;layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d4030ull;
        layer.texels={0x10392711u,0x40713531u,0x79205241u,0x80542763u};
        layer.blend=Blend::over;layer.linear=filters!=0;layer.alpha_test=filters==2;layer.reference=65;
        layer.alpha_fail=ordered ? 1 : 0;
        if (ordered && (mu&1u)) layer.compare=3;
        auto item=recipe(layer,format,0x5102,depth_format);
        const bool fractional=ordered && address>=15; // strict region-repeat and GEQUAL repeat both retain fractional D32
        const bool transparent_block=ordered && address==0;
        if (transparent_block) {
            // One interior 2x2 footprint is entirely transparent. Adjacent
            // footprints straddle its edge and must still write color or Z.
            std::array<unsigned,16> texels{};
            for (unsigned y=0;y<4;++y) for (unsigned x=0;x<4;++x)
                texels[y*4+x]=(x<2 && y<2) ? 0x00473151u : layer.texels[(x+y)%4];
            item.state.ctx[0].tex0^=(3ull<<26)|(3ull<<30); // 2x2 -> 4x4
            gpu::publish_image({{layer.image,0,0},4,4,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(texels.data()),sizeof texels}});
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (auto &vertex:geometry->vertices) {
            vertex.uv={4*vertex.uv[0]-1,4*vertex.uv[1]-2};
            vertex.extra={128,128,128,128};
        }
        item.source.geometry=geometry;
        // Region clamp U pins the high side, V the low side. Region repeat
        // uses different AND/OR masks on the two axes.
        const unsigned ulo=mu==2 ? 1 : 0,uhi=1,vlo=mv==2 ? 0 : 1,vhi=0;
        item.state.ctx[0].clamp=mu|(mv<<2)|(std::uint64_t(ulo)<<4)|(std::uint64_t(uhi)<<14)|
            (std::uint64_t(vlo)<<24)|(std::uint64_t(vhi)<<34);
        const auto draw=[&](unsigned id) {
            item.source.program=fixture_model(id);
            item.source.instance=0x5100+id;
            return cold_and_repeated_world([&](bool repeated) {
                if(repeated)++item.source.frame;
                if (fractional) {
                    initialize_fixture_target(item.state);
                    seed_fixture_planes([&](unsigned x,unsigned) {
                        const float prior=layer.z+(x<width/2 ? -.5f : .5f);
                        return PlaneSeed{background,unsigned(prior),prior};
                    });
                    publish(layer);
                }
                const auto shared_before=paired_repeat_draws[1],prepared_before=prepared_vertex_draws[1];
                const auto interlock_before=interlock_coverage_draws,repeat_interlock_before=interlock_repeat_draws;
                const auto before=stock_unlit_draws,covered_before=covered_field_draws,repeat_before=covered_repeat_draws;
                queue(item);measure_world=true;
                const auto encoder=encode(!fractional);
                measure_world=false;
                if (ordered && g_gpu.unlit_coverage_interlock) {
                    const bool eligible=id==6 && !(mu&1u) && !fractional;
                    need(interlock_coverage_draws-interlock_before==unsigned(eligible),
                         "one interlocked RGB draw for stock GEQUAL, with strict and fractional fallback");
                    if(g_gpu.unlit_coverage_repeat)
                        need(interlock_repeat_draws-repeat_interlock_before==unsigned(eligible && !mu && !mv),
                             "only exact repeat on both axes uses specialized interlock coverage");
                } else if (ordered) {
                    need(covered_field_draws!=covered_before,"ordered alpha coverage executed on Vulkan");
                    if (g_gpu.paired_roster_layout && g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local)
                        need((paired_repeat_draws[1]!=shared_before)==(id==6 && !mu && !mv && !fractional),
                             "shared paired pipeline admits exact coverage and preserves fractional D32 fallback");
                    if (g_gpu.paired_vertex_layout && g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local &&
                        (repeated || !(id==6 && !mu && !mv && !fractional)))
                        need((prepared_vertex_draws[1]!=prepared_before)==(id==6 && !mu && !mv && !fractional),
                             "the prepared vertex buffer executes the admitted material mode");
                    need((covered_repeat_draws!=repeat_before)==(id==6 && !mu && !mv),
                        "repeat coverage selects the exact unlit model and texture address family");
                }
                if ((ordered && g_gpu.covered_field_module) || g_gpu.pc_dual_source) need((stock_unlit_draws!=before)==(id==6),
                    "the two model programs executed their distinct stock fragment paths");
                return read_exact_planes(encoder,*SC.target().gen);
            });
        };
        const auto reference=draw(8),actual=draw(6);
        need(same_planes(actual,reference),
             "stock triangle GS address modes retain exact RGBA8, R32 and D32");
        if (!layer.alpha_test) need(std::ranges::any_of(actual.color,[](auto color) { return color!=background; }),
                                   "stock triangle sampler rasterized the comparison geometry");
    }
    std::puts(ordered ? "PASS ordered HiP coverage retains RGBA8, raw Z16 and fractional D32 across all GS address pairs." :
        "PASS unlit HiP stock sampler matches every GS address pair for point, hardware and alpha-tested bilinear.");
}

void model_cutout_edges() {
    constexpr unsigned ink=0x80684828u;
    initialize(PSMCT24,width,height,PSMZ16);
    const auto sample=[&](unsigned program,unsigned wrap,unsigned padding) {
        Layer leaf;
        leaf.w=32;leaf.linear=true;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=64;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x53545100ull;
        leaf.texels={ink,padding,ink,padding};
        auto item=recipe(leaf,PSMCT24,0x53545100u+program,PSMZ16);
        item.source.program=fixture_model(program);
        item.state.ctx[0].clamp=wrap;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for(auto &vertex:mesh->vertices) {
            vertex.extra={128,128,128,128};
            vertex.q=.75f+.25f*vertex.uv[0];
        }
        item.source.geometry=mesh;
        const auto before=repeat_modulate_draws;
        queue(item);measure_world=true;
        const auto encoder=encode();
        measure_world=false;
        if(program==6 && !wrap && (padding>>24)==128 && g_gpu.world_indirect && g_gpu.pc_dual_source)
            need(repeat_modulate_draws>before,"opaque ST/Q retains the hardware repeat sampler");
        return read_exact_planes(encoder,*SC.target().gen);
    };
    for(unsigned wrap:{0u,5u})for(unsigned program:{6u,8u}) {
        const auto reference=sample(program,wrap,ink&0xffffffu);
        for(unsigned padding:{0u,0xff00ffu})
            need(same_planes(sample(program,wrap,padding),reference),
                 "transparent RGB tinted a projected ST/Q edge or changed its depth");
        // On either side of AREF, calculate the exact center weight from S/Q.
        // The rejected sample still contributes to RGB through FB_ONLY.
        for(unsigned x:{21u,22u}) {
            const double s=(x+.5-8)/32,q=.75+.25*s;
            const unsigned alpha=unsigned(std::lround(128*(1.5-2*s/q)));
            const auto color=compose(background,(ink&0xffffffu)|(alpha<<24),Blend::over,PSMCT24);
            const auto at=20*width+x,z=alpha>=64 ? 100u : 0u;
            need(reference.exact[at]==z && reference.depth[at]==z*depth_unit,"ST/Q edge changed AREF");
            for(unsigned shift:{0u,8u,16u})
                need(std::abs(int((reference.color[at]>>shift)&255u)-int((color>>shift)&255u))<=1,
                     "ST/Q edge changed the authored opacity");
        }
    }
    sample(6,0,0x80415161u);
}

void indexed_minification_pixels() {
    initialize(PSMCT24,width,height,PSMZ16);
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x494d494eull;
    // Four texels per pixel in both axes. At pixel centers the GS reads
    // black. Every lower level of this checkerboard is exactly mid-grey.
    std::array<std::uint8_t,128*64> rows{};
    for(unsigned i=0;i<rows.size();++i)rows[i]=(i/64)%2 ? 0x01 : 0x10;
    gpu::publish_image({{image,0,0},128,128,PSMT4,rows});
    Layer layer;layer.w=layer.h=32;layer.blend=Blend::over;
    layer.alpha_test=true;layer.alpha_fail=1;layer.reference=64;
    auto item=recipe(layer,PSMCT24,0x494d494e,PSMZ16);
    item.source.program=fixture_model(6);
    item.source.prim|=16u;item.state.prim=item.source.prim;
    item.source.image_source={image,0,0};
    item.source.palette_source={{image+1,0,0},0,16,0,0,scene_source::PaletteSource::Order::linear};
    auto &ctx=item.state.ctx[0];
    ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT4)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34);
    ctx.tex1=(1u<<5)|(1u<<6);ctx.clamp=0;
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    for(auto &v:mesh->vertices) {
        v.extra={128,128,128,128};
        for(auto &c:v.uv)c+=.5f/128;
    }
    item.source.geometry=mesh;
    for(bool opaque:{true,false,true}) {
        std::array<unsigned,16> palette{};
        palette.fill(0x80fefefeu);palette[0]=opaque ? 0x80000000u : 0;
        gpu::publish_image({{image+1,0,0},16,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        ++item.source.frame;
        queue(item);
        const auto pixels=read_exact_planes(encode(),*SC.target().gen);
        for(unsigned y=6;y<34;++y)for(unsigned x=10;x<38;++x) {
            const auto i=y*width+x,z=opaque ? 100u : 0u;
            need(pixels.exact[i]==z && pixels.depth[i]==z*depth_unit,"indexed minification changed FB_ONLY depth");
            if(!opaque)need(pixels.color[i]==background,"transparent taps changed the background");
            else for(unsigned shift:{0u,8u,16u})
                need(std::abs(int((pixels.color[i]>>shift)&255u)-127)<=1,"opaque indexed minification lost mip sampling");
        }
    }
}

void uniform_repeat_feedback_pixels(unsigned log_width,unsigned log_height) {
    if (!g_gpu.covered_field_module || !g_gpu.map_ordered_local) return;
    initialize(PSMCT24,width,height,PSMZ16);
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x554e49464f52ull;
    constexpr std::array<std::uint8_t,8> indices{0x10,0x32,0x54,0x76,0x98,0xba,0xdc,0xfe};
    gpu::publish_image({{image,0,0},1u<<log_width,1u<<log_height,PSMT4,indices});
    enum class Texture { solid,alpha,mixed };
    // Keep the first texel unchanged while revoking each stronger certificate,
    // then republish the original image under the same palette identity.
    for (auto texture:{Texture::solid,Texture::alpha,Texture::mixed,Texture::solid}) {
        std::array<unsigned,16> palette{};
        constexpr std::array alpha{128u,0u,64u,65u,127u,1u,32u,96u};
        for (unsigned i=0;i<palette.size();++i) {
            const auto rgb=texture==Texture::mixed && i ? (i*0x0d0409u) : 0x2137e9u;
            palette[i]=((texture==Texture::solid ? 128u : alpha[i%alpha.size()])<<24)|rgb;
        }
        gpu::publish_image({{image+1,0,0},16,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        for (unsigned mode:{1u,2u}) for (unsigned uv_case=0;uv_case<6;++uv_case) {
            Layer layer;layer.blend=Blend::over;layer.alpha_test=true;layer.alpha_fail=1;
            layer.reference=mode==1 ? 65 : 129;
            auto item=recipe(layer,PSMCT24,0x554e00+16*mode+uv_case,PSMZ16);
            item.source.prim|=16u;item.state.prim=item.source.prim;
            item.source.image_source={image,0,0};
            item.source.palette_source={{image+1,0,0},0,16,0,0,scene_source::PaletteSource::Order::linear};
            auto &ctx=item.state.ctx[0];
            ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT4)<<20)|
                (std::uint64_t(log_width)<<26)|(std::uint64_t(log_height)<<30)|(1ull<<34);
            ctx.tex1=(1u<<5)|(1u<<6);ctx.clamp=0;
            auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            for (auto &v:geometry->vertices) {
                const auto [u,w]=v.uv;
                const float opacity=(mode==1 ? 127.f : 254.f)*u+.999f;
                v.extra={141.f,97.f,183.f,opacity};
                switch (uv_case) {
                case 0: v.uv={4*u-1.1875f,3*w-2.125f};break;
                case 1: v.uv={u-.125f,w-.125f};break;
                case 2: v.uv={-.125f,-.125f};break;
                case 3: v.uv={std::nextafter(-.125f,-1.f),std::nextafter(.875f,1.f)};break;
                case 4: v.uv={1048576.f+u,-1048576.f+w};break;
                default:v.uv={3*u-.1875f,-4*w+1.0625f};v.q=.75f+.25f*u;break;
                }
            }
            item.source.geometry=geometry;
            const auto draw=[&](unsigned program,bool paired=true) {
                item.source.program=fixture_model(program);
                ++item.source.instance;
                return cold_and_repeated_world([&](bool repeated) {
                    if(repeated)++item.source.frame;
                    const auto roster=g_gpu.paired_roster_layout;
                    if (!paired)g_gpu.paired_roster_layout=nullptr;
                    const auto paired_before=paired_repeat_draws[mode],prepared_before=prepared_vertex_draws[mode];
                    const auto node=queue(item);measure_world=true;
                    const auto encoder=encode();measure_world=false;
                    g_gpu.paired_roster_layout=roster;
                    if (program==6) {
                        need(bool(node->material->uniform_texel_buffer)==(texture!=Texture::mixed),
                             "repeat feedback follows the current decoded palette certificate");
                        if (roster && g_gpu.world_indirect && g_gpu.pc_dual_source) {
                            need((paired_repeat_draws[mode]>paired_before)==paired,
                                 "uniform repeat exercises paired coverage and signed feedback");
                            if(g_gpu.paired_vertex_layout && (repeated || !paired))
                                need((prepared_vertex_draws[mode]>prepared_before)==paired,
                                     "uniform repeat exercises prepared vertices for both feedback modes");
                        }
                    }
                    return read_exact_planes(encoder,*SC.target().gen);
                });
            };
            const auto reference=draw(8),actual=draw(6);
            need(same_planes(actual,reference),"uniform repeat seams, finite large ST and fractional alpha preserve RGBA8/R32/D32");
            if (uv_case==0) {
                need(std::ranges::any_of(actual.exact,[](auto z){return z!=0;}) &&
                     std::ranges::any_of(actual.color,[](auto color){return color!=background;}),
                     "uniform repeat comparison paints color and accepted depth");
                need(same_planes(draw(6,false),reference),
                     "fallback ordered coverage and map repeat sampling retain all three planes");
            }
        }
    }
    std::printf("PASS uniform repeat feedback %ux%u: palette revisions, wrap seams, large ST/Q and exact alpha thresholds.\n",
                1u<<log_width,1u<<log_height);
}

void repeat_modulate_pixels(unsigned depth_format) {
    initialize(PSMCT24,width,height,depth_format);
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x524550454154ull;
    std::array<std::uint8_t,128*128> indices{};
    for (unsigned y=0;y<128;++y) for (unsigned x=0;x<128;++x) indices[y*128+x]=(11*x+19*y)&255;
    gpu::publish_image({{image,0,0},128,128,PSMT8,indices});
    enum class Texture { none,mixed,solid,variable_alpha };
    constexpr std::array textures{Texture::none,Texture::mixed,Texture::solid,Texture::variable_alpha};
    for (auto texture:textures) for (auto blend:{Blend::replace,Blend::over}) {
        const bool textured=texture!=Texture::none;
        if (depth_format!=PSMZ16 && (texture==Texture::solid || texture==Texture::variable_alpha))continue;
        if (textured && blend==Blend::replace) {
            // Republish the same CLUT identity. The first texel alone cannot
            // distinguish the solid image from its variable-alpha successor.
            std::array<unsigned,256> palette{};
            for (unsigned i=0;i<palette.size();++i) {
                const auto rgb=texture==Texture::mixed ? (i*0x010103u&0xffffffu) : 0x2137e9u;
                const auto alpha=texture==Texture::mixed ? (0x60u|((i+32)%48)) :
                    texture==Texture::solid ? 128u : 128u-(i%48);
                palette[i]=(alpha<<24)|rgb;
            }
            gpu::publish_image({{image+1,0,0},256,1,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        }
        Layer leaf;leaf.blend=blend;
        // Cross the Z16 ceiling and the packed Z24 wrap in both directions.
        // The latter gives the interpolator deltas near either end of Z24.
        if (depth_format==PSMZ24) {
            leaf.z=textured ? 16777212.f : 16777220.f;
            leaf.dx=textured ? 16.f : -16.f;
        } else {
            leaf.z=65540.f;leaf.dx=-16.f;
        }
        auto item=recipe(leaf,PSMCT24,0x5245,depth_format);
        if (textured) {
            item.source.prim|=16u;item.state.prim=item.source.prim;
            item.source.image_source={image,0,0};
            item.source.palette_source={{image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
            auto &ctx=item.state.ctx[0];
            ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34);
            ctx.tex1=(1u<<5)|(1u<<6);
            ctx.clamp=0;
        }
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (unsigned i=0;i<mesh->count;++i) {
            auto &v=mesh->vertices[i];
            v.extra={128.f+i*3,245.f-i*5,77.f+i*7,blend==Blend::over ? 95.f : 128.f};
            v.uv={4*v.uv[0]-.00390625f,5*v.uv[1]-.75f};
            v.local[2]+=.5f*i;
            v.local[3]=float(i+2); // rigid projection ignores the authored weight lane
            v.q=.75f+.0625f*i;
        }
        item.source.geometry=mesh;
        if(depth_format==PSMZ16) {
            const auto local=mesh->vertex(0).local;
            need(local[2]==65540.f && local[3]!=1.f,
                 "integer Z boundary exercises device projection with nonunit source W");
        }
        enum class Projection { ordinary, oversized, ambiguous_gain };
        const auto draw=[&](unsigned id,Projection projection=Projection::ordinary) {
            auto m=fixture_model(id);
            if (id==7 || id==9 || id==10) {
                m->camera[0][3]=0.00017f;m->camera[1][3]=-.00006f;
                m->eye={.079f,-.127f,0,0};m->color={1.01f,.87f,.92f,1.25f};
                if (projection==Projection::ambiguous_gain)m->color[0]=1.f+0x1p-23f;
                if (id==10) {
                    auto expression=std::make_shared<scene_source::WorldUvExpression>();
                    expression->literal={std::bit_cast<unsigned>(.321f),std::bit_cast<unsigned>(-.139f)};
                    m->uv=std::make_shared<scene_source::WorldUvValue>(std::move(expression));
                }
            }
            item.source.program=m;item.source.instance=0x524500+id;
            return cold_and_repeated_world([&](bool repeated) {
                if(repeated)++item.source.frame;
                const auto before=repeat_modulate_draws,shared_before=paired_repeat_draws[0],prepared_before=prepared_vertex_draws[0];
                const auto masks_before=opaque_repeat_attachment_draws;
                const auto node=queue(item);measure_world=true;
                const auto encoder=encode();
                measure_world=false;
                if (textured && id==6 && depth_format==PSMZ16) {
                    const auto &material=*node->material;
                    need(bool(material.uniform_texel_buffer)==(texture!=Texture::mixed),
                         "level-zero descriptor follows each decoded palette revision");
                    if (texture==Texture::solid) {
                        WorldMaterial alternate;
                        alternate.setup=material.setup;alternate.native_image=material.native_image;
                        alternate.replacement=std::make_shared<WorldImage>();
                        need(!can_use_stock_level_zero(alternate),"replacement keeps its own sampling chart");
                        alternate.replacement.reset();alternate.setup[36]=1;
                        need(!can_use_stock_level_zero(alternate),"active mip policy keeps the full sampler");
                    }
                }
                // The original rigid chart also selects the device model path when
                // this recording thread uses a different rounding direction.
                const bool rigid=std::fegetround()==FE_TONEAREST;
                if (g_gpu.paired_roster_layout && g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local) {
                    const bool paired=rigid && id!=8 && depth_format==PSMZ16;
                    need((paired_repeat_draws[0]!=shared_before)==paired,
                         "shared paired pipeline is limited to the certified ordinary Z16 domain");
                    if (paired && blend==Blend::replace) {
                        const bool writes_depth=!(item.state.ctx[0].zbuf&(1ull<<32));
                        const auto expected=writes_depth ? 3u : 0u;
                        need(opaque_repeat_attachment_draws[expected]>masks_before[expected] &&
                             opaque_repeat_attachment_draws[writes_depth ? 0u : 3u]==masks_before[writes_depth ? 0u : 3u] &&
                             opaque_repeat_attachment_draws[1]==masks_before[1] && opaque_repeat_attachment_draws[2]==masks_before[2],
                             "ordinary repeat replaces RGB directly and only writes the configured depth planes");
                    }
                }
                const bool prepared=rigid && projection!=Projection::oversized && id!=8 && depth_format==PSMZ16;
                if (g_gpu.paired_vertex_layout && g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local &&
                    (repeated || !prepared))
                    need((prepared_vertex_draws[0]!=prepared_before)==prepared,
                         "the prepared vertex buffer executes the admitted material mode");
                if (g_gpu.world_indirect && g_gpu.pc_dual_source)
                    need((repeat_modulate_draws!=before)==(rigid && id!=8 && depth_format!=PSMZ32),
                         "repeat material uses its native depth domain and keeps full Z32 on the exact path");
                return read_exact_planes(encoder,*SC.target().gen);
            });
        };
        const auto ref=draw(8),actual=draw(6);
        need(same_planes(actual,ref) &&
             std::ranges::count(actual.color,background)<int(width*height-16),
             "repeated 128x128 indexed model and untextured tint match general RGBA8/R32/D32");
        if (depth_format!=PSMZ16 || texture!=Texture::mixed || blend!=Blend::replace) continue;
        {
            item.state.ctx[0].zbuf|=1ull<<32;
            const auto readonly_ref=draw(8),readonly_repeat=draw(6);
            item.state.ctx[0].zbuf&=~(1ull<<32);
            need(readonly_ref==readonly_repeat && readonly_repeat.color==actual.color &&
                 std::ranges::all_of(readonly_repeat.exact,[](auto z){return z==0;}) &&
                 std::ranges::all_of(readonly_repeat.depth,[](auto z){return z==0;}),
                 "paired read-only repeat preserves both depth planes while comparing and painting the same samples");
        }
        if (g_gpu.paired_vertex_layout) {
            const auto group_program=item.source.program; // program 6 on both device routes
            // The reference and candidate use the same material inputs. Only
            // the reference is forbidden from using the prepared layout.
            const auto resident_draw=[&](unsigned id,Projection projection=Projection::ordinary) {
                struct Restore {
                    decltype(g_gpu.paired_vertex_layout) layout=std::exchange(g_gpu.paired_vertex_layout,nullptr);
                    ~Restore() { g_gpu.paired_vertex_layout=layout; }
                } restore;
                return draw(id,projection);
            };
            const auto check_device_projection=[&](unsigned id,const char *label,Projection projection=Projection::ordinary) {
                const auto reference=resident_draw(id,projection);
                need(reference==draw(id,projection),label);
            };
            for (unsigned id:{7u,9u,10u}) {
                const auto old=resident_draw(id);
                const auto expanded=draw(id);
                need(old==expanded &&
                     std::ranges::count(expanded.color,background)<int(width*height-16),
                     "prepared vertices preserve clip W, Gouraud color gain and dynamic UV dependencies");
            }
            if (g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local) {
                using Topology=scene_source::WorldTopology;
                using View=scene_source::WorldGeometry::VertexView;
                const auto original_prim=item.source.prim;
                for (auto topology:{Topology::triangles,Topology::strip,Topology::fan}) {
                    // The strip omits one leading and two interior triangles.
                    // Its first survivor retains the odd original winding.
                    const auto corners=topology==Topology::triangles ? std::vector<unsigned>{0,0,1,0,1,2,3,4,5} :
                        topology==Topology::strip ? std::vector<unsigned>{0,0,2,1,4,4,2,0,1} : std::vector<unsigned>{0,0,1,4,2};
                    auto table=std::make_shared<View::Table>();
                    table->reserve(corners.size());
                    for (unsigned i=0;i<corners.size();++i) {
                        auto &v=table->emplace_back(mesh->vertex(corners[i]));
                        v.extra={40.f+7*i,72.f+11*i,153.f-3*i,65.f+9*i};
                        v.uv={float(i)/8,1.f-float(i)/7};
                    }
                    auto view=std::make_shared<View>(table,true,0,table->size());
                    auto geometry=std::make_shared<scene_source::WorldGeometry>(std::move(view));
                    geometry->revision=mesh->revision;
                    geometry->topology=topology;
                    geometry->count=unsigned(corners.size());
                    item.source.geometry=geometry;
                    item.source.prim=(original_prim&~7u)|unsigned(topology);item.state.prim=item.source.prim;
                    ++item.source.resource;
                    const auto resident=resident_draw(6);
                    const auto before=prepared_vertex_draws[0];const auto prepared=draw(6);
                    need(prepared_vertex_draws[0]>before && resident==prepared &&
                         std::ranges::count(prepared.color,background)<int(width*height-16),
                         "prepared vertices preserve visible original list, strip and fan ordinals in all three planes");
                }
                item.source.geometry=mesh;item.source.prim=item.state.prim=original_prim;
                ++item.source.resource;
            }
            const auto draw_group=[&](bool batched,bool rollover=false) {
                auto saved=g_gpu.paired_vertex_layout;
                if (!batched)g_gpu.paired_vertex_layout=nullptr;
                const vulkan_test::Owned<At1VkEncoder,at1VkEncoderRelease> admission(
                    rollover ? at1VkBeginEncoding(g_device) : nullptr);
                std::vector<Recipe> members;
                for (unsigned i=0;i<9;++i) {
                    if (rollover && (i==2 || i==5)) {
                        // Keep earlier meshes live while the next immutable
                        // local positions occupy a different GPU page.
                        world_geometry_pages.flush();world_geometry_pages.reset();
                    }
                    auto member=item;
                    member.source.program=group_program;
                    member.source.instance=0x5ac000u+i;
                    member.source.resource=0x5ac100u+i;
                    auto geometry=std::make_shared<scene_source::WorldGeometry>(*mesh);
                    geometry->count=(i&1) ? 3 : 6;
                    for (auto &v:geometry->vertices) {
                        v.local[0]+=float(i%4);
                        v.extra[0]+=float(i*7);
                    }
                    member.source.geometry=geometry;
                    member.source.model[3][0]=float(i<4 ? 4 : 9);
                    members.push_back(member);
                    const auto published=queue(member);
                    // Publication alone no longer occupies a GPU page. An
                    // explicit first reader makes the forced rollover real.
                    if(rollover)admit_world_geometry(*published,admission.get());
                }
                return cold_and_repeated_world([&](bool repeated) {
                    if(!batched)g_gpu.paired_vertex_layout=nullptr;
                    if(repeated)for(auto &member:members) {
                        ++member.source.frame;queue(member);
                    }
                    const auto before=prepared_vertex_draws[0],stock_before=repeat_modulate_draws;
                    measure_world=true;
                    const auto encoder=encode();
                    measure_world=false;
                    const auto rows=prepared_vertex_draws[0]-before;
                    need(repeat_modulate_draws>stock_before,"the nine rigid meshes execute the repeat material");
                    if(repeated || !batched || !g_gpu.map_ordered_local)
                        need(rows==(batched && g_gpu.map_ordered_local ? (rollover ? 4u : 2u) : 0u),
                             "prepared draws retain their pose and resident geometry page");
                    if (repeated && batched && !rollover) std::printf("RIGID_ROWS route=%s draws=%u\n",
                                             g_gpu.map_ordered_local ? "local" : "ordinary",rows);
                    g_gpu.paired_vertex_layout=saved;
                    return read_exact_planes(encoder,*SC.target().gen);
                });
            };
            if (g_gpu.world_indirect && g_gpu.pc_dual_source) {
                const auto expected=draw_group(false),grouped=draw_group(true);
                need(grouped==expected,
                    "merged material groups retain RGBA8, R32 and D32 at each of the two poses");
                need(draw_group(false,true)==draw_group(true,true),
                    "prepared source corners survive geometry page rollover in all three planes");
            }
            if (g_gpu.world_indirect && g_gpu.pc_dual_source) {
                auto winding=std::make_shared<scene_source::WorldGeometry>(*mesh);
                winding->count=9;winding->vertices.resize(9);
                winding->vertices[6]=mesh->vertices[0];winding->vertices[7]=mesh->vertices[2];
                winding->vertices[8]=mesh->vertices[1];
                item.source.geometry=winding;item.source.resource+=10;
                const auto all=resident_draw(6);
                std::vector<unsigned> sizes;captured_prepared_sizes=&sizes;
                const auto culled=draw(6);
                captured_prepared_sizes=nullptr;
                if (g_gpu.map_ordered_local)
                    need(sizes==std::vector<unsigned>{9},"device winding rejection receives all source triangles");
                else need(sizes.empty(),"the ordinary route uses resident vertices");
                need(all==culled,
                     "winding preserves all three attachment planes on the selected route");
            }
            if (g_gpu.world_indirect && g_gpu.pc_dual_source) {
                auto colored=std::make_shared<scene_source::WorldGeometry>(*mesh);
                for(auto &v:colored->vertices)v.extra[0]=1.f-0x1p-23f;
                item.source.geometry=colored;
                item.source.resource+=20;
                check_device_projection(9,"a gain crossing the signed-byte conversion step keeps the original device arithmetic",
                                        Projection::ambiguous_gain);

                auto distant=std::make_shared<scene_source::WorldGeometry>(*mesh);
                for (auto &v:distant->vertices)v.local[2]=0x1p28f;
                item.source.geometry=distant;
                item.source.resource+=30;
                check_device_projection(6,"out-of-domain GS fixed-point conversion retains the original device arithmetic");
            }
            const auto original_rounding=std::fegetround();
            if (std::fesetround(FE_DOWNWARD)==0) {
                check_device_projection(7,"non-default host rounding retains the device projection and all depth samples");
                std::fesetround(original_rounding);
            }

            // Only emitted triangle indices consume the prepared vertex page.
            struct SizeCase { unsigned vertices,resource_step; bool sparse; const char *label; };
            constexpr unsigned page_vertices=(2u<<20)/sizeof(PairedWorldVertex);
            constexpr SizeCase cases[]{
                {60003,50,true,"sparse geometry prepares its surviving triangles and preserves all three attachment planes"},
                {(page_vertices/3+1)*3,100,false,"large meshes retain the original raster path and do not allocate a partial vertex stream"}
            };
            for (const auto &test:cases) {
                auto geometry=std::make_shared<scene_source::WorldGeometry>(*mesh);
                geometry->count=test.vertices;
                geometry->vertices.resize(test.vertices,mesh->vertices[0]);
                if (!test.sparse) for (unsigned i=6;i<test.vertices;++i) {
                    geometry->vertices[i]=mesh->vertices[i%3];
                    geometry->vertices[i].local[0]+=float(1000+i/3);
                }
                item.source.geometry=geometry;
                item.source.resource+=test.resource_step;
                check_device_projection(7,test.label,test.sparse ? Projection::ordinary : Projection::oversized);
            }
        }
    }
    std::puts("PASS indirect repeated indexed materials preserve stock modulation, tints, blend and Z.");
}

void opaque_repeat_over_snapshot() {
    // CT24 protects the physical alpha byte, even for a source coverage far
    // below unity. Half the rectangle passes GEQUAL and half is occluded.
    constexpr unsigned rgb=0x1156d5,source_z=100;
    for (const bool zwrite:{false,true}) {
        Layer layer;layer.z=source_z;layer.zwrite=zwrite;
        const auto seed_color=[](unsigned x,unsigned y) {
            return ((19u*x+13u*y)&255u)<<24 | (83u*x&255u)<<16 | (59u*y&255u)<<8 | ((7u*x+3u*y)&255u)|1u;
        };
        const auto draw=[&](bool snapshot) {
            initialize(PSMCT24,width,height,PSMZ16);
            auto item=recipe(layer,PSMCT24,0x524f,PSMZ16);
            // Preserve red bit zero. It is set in both source and every
            // destination pixel, so the exact bit mask forces an equivalent snapshot.
            if (snapshot) item.state.ctx[0].frame|=1ull<<32;
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            for (auto &v:mesh->vertices) v.extra={213,86,17,39};
            item.source.geometry=mesh;
            auto model=fixture_model(6);
            item.source.program=model;
            seed_fixture_planes([&](unsigned x,unsigned y) {
                const unsigned prior=x<width/2 ? 70 : 130;
                return PlaneSeed{seed_color(x,y),prior,float(prior)};
            });
            const auto copies=world_color_copies,draws=repeat_modulate_draws;
            queue(item);measure_world=true;
            const auto enc=encode(false);
            measure_world=false;
            if (snapshot) need(world_color_copies>copies,"reference samples the previous CT24 attachment");
            else if (g_gpu.world_indirect && g_gpu.pc_dual_source)
                need(repeat_modulate_draws>draws,"opaque RGB-only material uses the repeat fragment shader");
            scene_export_depth(enc,fixture_color);
            const auto surface=scene_read_surface(fixture_color);
            return read(enc,surface.color.color,surface.depth,width,height,surface.integer);
        };
        const auto reference=draw(true),actual=draw(false);
        need(same_planes(actual,reference),
             "opaque repeat matches the destination snapshot in RGBA8, R32 and D32");
        for (const unsigned x:{16u,24u,40u}) {
            constexpr unsigned y=20;
            const auto i=width*y+x,prior=seed_color(x,y);
            const unsigned color=x<width/2 ? (prior&0xff000000u)|rgb : prior;
            const unsigned depth=x<width/2 ? (zwrite ? source_z : 70u) : 130u;
            need(actual.color[i]==color && actual.exact[i]==depth && actual.depth[i]==depth*depth_unit,
                 "source replaces visible RGB while preserving destination alpha and the configured depth writes");
        }
    }
    std::puts("PASS opaque CT24 repeat matches destination snapshots with depth writes enabled and disabled.");
}

void unlit_depth_bound_pixels() {
    struct Case { float left,right,prior;unsigned depth_format,mask; };
    // Equal native Z despite distinct floats; Z16 saturation; positive and
    // negative 24-bit wrap deltas. The reference model retains full clip Z.
    for (const Case c:std::array<Case,5>{{{200.125f,200.875f,200.f,PSMZ16,0xffff},
            {65535.f,65538.f,65535.f,PSMZ16,0xffff},{65537.f,65537.75f,65535.f,PSMZ16,0xffff},
            {16777214.f,16777218.f,300.f,PSMZ24,0xffffff},{16777220.f,16777214.f,299.f,PSMZ24,0xffffff}}}) {
        initialize(PSMCT24,width,height,c.depth_format);
        Layer leaf;leaf.z=c.left;leaf.dx=c.right-c.left;leaf.alpha_test=true;leaf.reference=64;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x4445505448ull;leaf.blend=Blend::over;
        leaf.texels={0x20623218,0x80613019,0x80412315,0x32684918};
        auto item=recipe(leaf,PSMCT24,0x44455,c.depth_format);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (auto &v:geometry->vertices) v.extra={128,128,128,128};
        item.source.geometry=geometry;
        for (const unsigned compare:{2u,3u}) {
            item.state.ctx[0].test=(item.state.ctx[0].test&~(3ull<<17))|(std::uint64_t(compare)<<17);
            const auto draw=[&](unsigned id) {
                initialize_fixture_target(item.state);
                // The high band occludes, the middle tests GEQUAL/GT at
                // equality and the low band passes. Only R32 saturates.
                seed_fixture_planes([&](unsigned,unsigned y) {
                    const auto prior=std::max(0.f,c.prior+(y<14 ? 64.5f : y<30 ? 0.f : -64.5f));
                    return PlaneSeed{background,std::min(unsigned(prior),c.mask),prior};
                });
                publish(leaf);
                auto m=fixture_model(id);
                item.source.program=m;item.source.instance=0x4440+id;
                queue(item);
                const auto encoder=encode(false);
                scene_export_depth(encoder,fixture_color);
                const auto surface=scene_read_surface(fixture_color);
                return read(encoder,surface.color.color,surface.depth,width,height,surface.integer);
            };
            const auto ref=draw(8),actual=draw(6);
            need(same_planes(actual,ref),
                 "unlit native bounds preserve full RGBA8/R32/D32 at wrap, equality and alpha failure");
            if (c.left<60000.f) need(actual.color[width*8+42]==background && actual.color[width*34+18]!=background,
                                    "fractional blocker occludes the upper band while the lower band remains visible");
        }
    }
    std::puts("PASS HiP native-depth bounds retain signed deltas, Z16 saturation, fractional occlusion and alpha failure.");
}

void prepared_depth_bound_pixels() {
    struct Case {float left,right;bool clipped;};
    // Include a certified flat code, an uncertain integer boundary, slopes,
    // saturation, equal wrapped codes, a wrap crossing and a rejected clip.
    constexpr std::array<Case,7> cases{{{200.125f,200.875f,false},{200.f,200.f,false},
        {200.f,280.125f,false},{65537.25f,65537.75f,false},{16777216.f,16777216.f,false},
        {16777214.f,16777218.f,false},{200.125f,200.875f,true}}};
    for(unsigned format:{PSMZ16,PSMZ16S,PSMZ24,PSMZ32})for(bool writes:{false,true})for(const auto c:cases) {
        Layer layer;layer.x=8.129f;layer.y=4.231f;layer.w=47.123f;layer.h=39.234f;
        layer.z=c.left;layer.dx=c.right-c.left;layer.zwrite=writes;
        auto item=recipe(layer,PSMCT24,0x444550u,format);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for(unsigned i=0;i<geometry->count;++i) {
            geometry->vertices[i].extra={77,98,123,128};
            geometry->vertices[i].local[3]=float(i+2);
        }
        item.source.geometry=geometry;
        const auto draw=[&](unsigned program) {
            // The reference export establishes the resident R32 replay owner.
            // Keep it for the prepared draw; encode() clears all three planes.
            if(program==8)initialize(PSMCT24,width,height,format);
            auto seed_model=fixture_model(6);
            // Author four ordinary depth writers in this same pass. A restored
            // composition may copy D32 into a new output and defer its R32
            // export, which correctly prevents prepared-pair admission.
            std::vector<Recipe> seeds;
            for(unsigned band=0;band<4;++band) {
                Layer base;base.x=0;base.y=float(band*(height/4));base.w=width;base.h=height/4;
                base.z=float(std::array{0u,200u,232u,1000u}[band]);
                auto seed=recipe(base,PSMCT24,0x444600u+band,format);
                auto mesh=std::make_shared<scene_source::WorldGeometry>(*seed.source.geometry);
                for(auto &v:mesh->vertices)v.extra={float(background&255u),float((background>>8)&255u),
                    float((background>>16)&255u),128.f};
                seed.source.geometry=mesh;seed.source.program=seed_model;seeds.push_back(std::move(seed));
            }
            auto model=fixture_model(program,c.clipped ? .5f : 1000000.f);
            item.source.program=model;item.source.instance=0x444500+program;
            return cold_and_repeated_world([&](bool repeated) {
                for(auto &seed:seeds) {
                    if(repeated)++seed.source.frame;
                    queue(seed);
                }
                if(repeated)++item.source.frame;
                queue(item);std::vector<unsigned> sizes;captured_prepared_sizes=&sizes;measure_world=true;
                const auto encoder=encode();measure_world=false;captured_prepared_sizes=nullptr;
                if(program==6 && g_gpu.paired_vertex_layout && g_gpu.map_ordered_local && g_gpu.world_indirect && g_gpu.pc_dual_source &&
                   (repeated || (format!=PSMZ16 && format!=PSMZ16S))) {
                    unsigned vertices=0;for(auto size:sizes)vertices+=size;
                    // Whole-mesh rejection runs before row preparation.
                    const unsigned expected=(format==PSMZ16 || format==PSMZ16S) ? 24u+6u*unsigned(!c.clipped) : 0u;
                    if(vertices!=expected)std::fprintf(stderr,"prepared bound route format=%x writes=%u left=%g right=%g clipped=%u program=%u vertices=%u expected=%u\n",
                        format,unsigned(writes),c.left,c.right,unsigned(c.clipped),program,vertices,expected);
                    need(vertices==expected,
                         "flat depth bound exercises the prepared Z16 route and other depth formats retain their path");
                }
                return read_exact_planes(encoder,*SC.target().gen);
            });
        };
        const auto reference=draw(8),actual=draw(6);
        need(actual==reference,"prepared flat, sloped, saturated, wrapped and clipped depth matches Model in all three planes");
        if(c.clipped)need(std::ranges::all_of(actual.color,[](auto color){return color==background;}),
                          "clipped prepared triangles do not reach attachments");
    }
    std::puts("PASS prepared flat-depth ceilings preserve RGBA8/R32/D32, read-only depth, wrap, slopes and clip rejection.");
}

void model_pixels() {
    constexpr unsigned source_color_program=6,material_fade_program=9;
    for (unsigned program:{source_color_program,material_fade_program}) for (bool textured:{false,true}) {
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
        constexpr float fade=.5f;
        model->clip={0,0,0,1000000};model->color={1,1,1,program==material_fade_program ? fade : 1.f};
        item.source.program=std::move(model);
        if (program==material_fade_program) {
            const auto faded=[](unsigned rgba) {return (rgba&0xffffffu)|(unsigned((rgba>>24)*fade)<<24);};
            if (textured) {
                for(auto &texel:layer.texels)texel=faded(texel);
            } else layer.color=faded(layer.color);
        }
        queue(item);const auto encoder=encode();
        oracle(read(encoder,SC.target().gen->color,SC.target().gen->depth),std::span(&layer,1),PSMCT32,
            program==material_fade_program?"model material fade":"model source opacity");
    }
    std::puts("PASS PC materials: model source opacity and material fade use the same color/depth contract.");
}

void check_map_feedback_target_changes(Recipe item,const Pixels &original) {
    constexpr unsigned at=12+8*width;
    constexpr unsigned color=0xc10e519au;
    const auto blend=[=](unsigned destination) {
        unsigned rgba=color&0xff000000u;
        for (const unsigned shift:{0u,8u,16u}) {
            const int src=(color>>shift)&255u,dst=(destination>>shift)&255u;
            rgba|=unsigned(std::clamp(dst+(((src-dst)*int(color>>24))>>7),0,255))<<shift;
        }
        return rgba;
    };
    const auto held=hw::scene_read_color(SC.target().gen->color_resource);
    const auto previous_depth=SC.target().gen->depth_owner;
    need(bool(held),"hold the source color through a later World write");

    const auto next_triangle=[&](unsigned z) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        mesh->count=3;
        mesh->vertices.resize(mesh->count);
        for (auto &vertex:mesh->vertices) {
            vertex.local[2]=z;
            vertex.extra={float(color&255u),float((color>>8)&255u),float((color>>16)&255u),float(color>>24)};
        }
        ++mesh->revision;
        item.source.geometry=std::move(mesh);
        ++item.source.frame;
        ++item.source.resource;
        ++item.source.instance;
        queue(item);
        // Keep the exact integer compare active through both owner changes.
        SC.target().gen->depth_owner->exact_float_view=false;
        const auto encoder=encode(false);
        return read(encoder,SC.target().gen->color,SC.target().gen->depth,width,height,SC.target().gen->depth_owner->integer);
    };

    const auto current=next_triangle(500);
    need(current.color[at]==blend(original.color[at]) && current.exact[at]==500 && current.depth[at]==500*depth_unit,
         "feedback writes the new color and shared depth after the fork");

    item.state.ctx[0].native_depth+=0x100u;
    initialize_fixture_target(item.state);
    submit(encode(false));
    const auto seed=read(at1VkBeginEncoding(g_device),SC.target().gen->color,
        SC.target().gen->depth,width,height,SC.target().gen->depth_owner->integer);
    const auto new_depth=next_triangle(300);
    need(new_depth.color[at]==blend(seed.color[at]) && new_depth.exact[at]==300 && new_depth.depth[at]==300*depth_unit,
         "feedback uses the replacement integer Z rather than the old plane with depth 500");

    const auto encoder=at1VkBeginEncoding(g_device);
    const auto previous=read(encoder,held.color,previous_depth->texture,width,height,previous_depth->integer);
    need(previous.color==original.color && previous.exact==current.exact && previous.depth==current.depth,
         "held color and retired depth retain their last written pixels");
    std::puts("PASS ordered map feedback after leased Color fork and Depth owner replacement.");
}

void check_triangle_slices() {
    using namespace scene_snapshot_batch;
    Footprint flat{{0,0,256,256},{{{32,32},{200,32},{32,200}}},true,2};
    const scene_snapshot_batch::Rect tile{0,140,256,20};
    const auto slice=horizontal_slice(flat,tile);
    need(slice.area() && slice.w<100,"horizontal edge leaves a bounded interval in the lower band");
    std::swap(flat.xy[0],flat.xy[2]);
    need(horizontal_slice(flat,tile)==slice,"the slice is independent of winding");
    need(!horizontal_slice(flat,{0,220,256,10}).area(),"band beyond the padded hull is empty");
    flat.inside=false;
    need(horizontal_slice(flat,tile)==tile,"uncertain projection preserves the clipped rectangle");
    flat.hull=true;
    need(horizontal_slice(flat,tile)==slice,"a certified clipped hull retains its slice without shared-edge admission");
    Footprint clipped{{0,0,256,256},{{{-32,-32},{288,-32},{-32,288}}},false,2,true};
    const auto clipped_slice=horizontal_slice(clipped,{0,180,256,40});
    need(clipped_slice.area() && clipped_slice.w<90,"viewport clipping preserves a narrow hull slice");
    need(!disjoint(clipped,clipped),"a clipped hull is not a shared-edge or disjointness proof");

    // Use the generator bits directly so the sample sequence is unchanged
    // across C++ libraries. Each vertex moves independently on both axes.
    std::mt19937 generator(440);
    const auto sample=[&] { return double(generator())/4294967296.0; };
    for (unsigned i=0;i<20000;++i) {
        Footprint shape{{0,0,256,256},{},i%2==0,sample()*8,true};
        Triangle actual;
        for (unsigned j=0;j<actual.size();++j) {
            // Alternating triangles cross any viewport edge. The hull proof
            // is independent of the stricter shared-edge `inside` proof.
            const auto coordinate=[&] { return shape.inside ? 18+220*sample() : -128+512*sample(); };
            const Point p{coordinate(),coordinate()};
            shape.xy[j]=p;
            actual[j]={p.x+shape.error*(2*sample()-1),p.y+shape.error*(2*sample()-1)};
        }
        for (unsigned j=0;j<40;++j) {
            const double u=sample(),v=sample()*(1-u),w=1-u-v;
            const auto px=u*actual[0].x+v*actual[1].x+w*actual[2].x;
            const auto py=u*actual[0].y+v*actual[1].y+w*actual[2].y;
            if (px<0 || px>=256 || py<0 || py>=256)continue;
            const auto x=unsigned(px),y=unsigned(py);
            const auto box=horizontal_slice(shape,{x/43*43,y/17*17,43,17});
            need(x>=box.x && x<box.x+box.w && y>=box.y && y<box.y+box.h,
                 "a fragment of the perturbed triangle must remain inside its scratch slice");
        }
    }
}

// The driver creates an otherwise identical pipeline with the general Model VS
// in the reference process. Exercise the actual mesh packing and both pose
// bindings; the caller compares every RGBA8, R32 and D32 pixel via SHA-256.
// Exercise the actual resident culler with no readable authoring vertex
// array. This also covers incomplete clip evidence: it must never cull.
void retained_line_clip_evidence() {
    using Topology=scene_source::WorldTopology;
    for (auto topology:{Topology::lines,Topology::line_strip}) for (bool visible:{false,true}) {
        scene_source::WorldGeometry geometry;
        geometry.revision=1;geometry.topology=topology;
        geometry.count=topology==Topology::lines ? 2 : 3;
        geometry.vertices.resize(geometry.count);
        for(unsigned i=0;i<geometry.count;++i)
            geometry.vertices[i].local={110.f+10.f*i,21.25f+i,222.f,1.f};
        if(visible)geometry.vertices.back().local[0]=24.f;

        WorldMeshPack packed(geometry);
        std::vector<std::uint32_t> words(packed.size());
        packed.pack(words);
        WorldMesh mesh;
        static_cast<WorldMeshTraits &>(mesh)=packed.traits;
        mesh.count=packed.vertex_count();
        mesh.line_clip=WorldLineClip(geometry);
        // The retained clip proof is independently owned. The full source
        // is not available in this fixture; the GPU allocation is already packed.
        std::vector<scene_source::WorldVertex>().swap(geometry.vertices);

        WorldUniform state{};
        state.model=identity;state.rect={width,height,height,1};
        state.parameters[1]=width;
        WorldModelUniform model{};
        model.info[0]=6;model.camera=identity;model.clip={0,0,1,8};
        const auto rejected=[&] {
            return outside_bounded_model_clip(mesh,state,model,{0,0,width,height});
        };
        need(rejected()==!visible,"retained line projection must not read released authoring vertices");
        mesh.line_clip.endpoints.pop_back();
        need(!rejected(),"incomplete line clip evidence must preserve the GPU draw");
        mesh.line_clip.endpoints.clear();
        need(!rejected(),"absent line clip evidence must preserve the GPU draw");
    }
}

Pixels measure_clip_planes(Recipe &item, unsigned w=width, unsigned h=height) {
    queue(item);
    world_raster_draws=0;
    measure_world=true;
    const auto encoder=encode();
    measure_world=false;
    return read_exact_planes(encoder,*SC.target().gen,w,h);
}

bool matches_clip_visibility(const Pixels &pixels, bool visible) {
    const auto depth_written=[](auto value) { return value!=0; };
    return std::ranges::any_of(pixels.color,[](auto color) { return color!=background; })==visible &&
           std::ranges::any_of(pixels.exact,depth_written)==visible &&
           std::ranges::any_of(pixels.depth,depth_written)==visible;
}

void unlit_line_bounds_planes() {
    using Topology=scene_source::WorldTopology;
    struct Case {float first,second,third; Topology topology; bool submitted,visible; float clip_z,scale_x{},scale_y{},limit{8};};
    constexpr Case cases[]{
        {10,31,0,Topology::lines,true,true,1},
        {110,120,0,Topology::lines,false,false,1}, // expanded quad misses the raster scissor
        {110,120,24,Topology::line_strip,true,true,9}, // inclusive W threshold and second pair crossing the aperture
        {7,34,0,Topology::lines,false,false,10}, // source HiP clip guard rejects the line
        {7,34,0,Topology::lines,false,false,-8}, // comparison is symmetric about clip.z
        {4106,4127,0,Topology::lines,false,false,1,1,0,2000}, // both wrap onscreen after failing HiP X
        {4106,4127,0,Topology::lines,true,true,1}, // with X disabled the wrapped line really draws
        {9,60,0,Topology::lines,false,false,1,-1,0,2000}, // one endpoint fails
        {4106,56,62,Topology::line_strip,true,true,1,1,0,2000}, // second segment survives
        {56,4106,62,Topology::line_strip,false,false,1,1,0,2000}, // both segments share a rejected endpoint
        {48,62,0,Topology::lines,true,true,1,1,0,2000}, // inclusive X threshold
        {48,62,0,Topology::lines,false,false,1,0,-1,2000}, // rejected by Y alone
    };
    for (unsigned n=0;n<std::size(cases);++n) {
        const auto &test=cases[n];
        initialize(PSMCT32,width,height,PSMZ16);
        Layer layer;auto item=recipe(layer,PSMCT32,0x4c4950+n,PSMZ16);
        item.source.prim=(item.source.prim&~7u)|unsigned(test.topology);
        item.state.prim=item.source.prim;
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        geometry->topology=test.topology;geometry->count=test.topology==Topology::lines ? 2 : 3;
        const std::array xs{test.first,test.second,test.third};
        for(unsigned i=0;i<geometry->count;++i) {
            geometry->vertices[i].local={xs[i],21.25f+i,222.f,1.f};
            geometry->vertices[i].extra={63,87,149,127};
        }
        item.source.geometry=geometry;
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=6;model->camera=model->normal=identity;
        model->clip={test.scale_x,test.scale_y,test.clip_z,test.limit};
        item.source.program=std::move(model);
        const auto pixels=measure_clip_planes(item);
        need(bool(world_raster_draws)==test.submitted,"HiP line bounds must preserve uncertain or crossing primitives");
        need(matches_clip_visibility(pixels,test.visible),
             "HiP line visibility must preserve color, raw and native depth coverage");
    }
}

void unlit_triangle_clip_w_planes() {
    for (unsigned program : {6u,7u,9u,10u}) for (bool outside : {false,true}) {
        initialize(PSMCT32,width,height,PSMZ16);
        Layer layer;
        auto item=recipe(layer,PSMCT32,0x574300+program,PSMZ16);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (unsigned i=0;i<geometry->count;++i) geometry->vertices[i].extra={78,93,156,124};
        item.source.geometry=geometry;
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=program;model->camera=model->normal=identity;
        model->color={1,1,1,1};
        // W=1, limit=8. The exact boundary survives the inclusive HiP test.
        model->clip={0,0,outside ? 10.f : 9.f,8};
        item.source.program=std::move(model);
        const auto pixels=measure_clip_planes(item);
        need(bool(world_raster_draws)==!outside,"only a fully rejected HiP mesh skips raster submission");
        need(matches_clip_visibility(pixels,!outside),
             "HiP mesh clip retains the inclusive boundary in RGBA8, R32 and D32");
    }
}

void rigid_triangle_footprint_samples() {
    constexpr raster::Viewport vp{{640,448},{640,448},{1728*16,1824*16},1};
    constexpr scene_snapshot_batch::Rect full{0,0,640,448};
    constexpr raster::Bounds bounds{{{-20,-20,0,1},{20,20,0,1}}};
    constexpr scene_source::Vector clip{1,1,2048.5f,2047.5f};
    auto chart=raster::identity_matrix;
    chart[3]={2048,2048,0,1};
    const auto visible=rigid_triangle_footprint(chart,clip,full,vp,bounds);
    need(visible.area() && visible!=full && visible==raster::Projection(chart).rigid_bounds(full,vp,bounds),
         "visible rigid sample retains the projected write footprint");
    chart[3][0]+=4096;
    need(!rigid_triangle_footprint(chart,clip,full,vp,bounds).area(),"HiP rejects wrapped X before raster projection");
    need(rigid_triangle_footprint(chart,{0,0,2048.5f,2047.5f},full,vp,bounds)==full &&
         rigid_triangle_footprint(chart,{1,1,1,1},full,vp,bounds)==full,
         "disabled clip axes or uncertain W retain conservative wrap coverage");
    chart[3][0]=2700;
    need(!rigid_triangle_footprint(chart,{0,0,1,1},full,vp,bounds).area(),
         "ordinary raster bounds still reject an unwrapped box with disabled clip axes");
}

void unlit_triangle_scissor_planes() {
    rigid_triangle_footprint_samples();
    struct Case {unsigned axis;float shear;bool wrap;bool submitted;};
    constexpr Case cases[]{
        {0,100,false,false}, {1,100,false,false}, // positive-W triangle lies beyond the viewport
        {0,0,false,true}, {0,4096,true,true}, // admitted triangle and wrapped GS coordinate
    };
    for (const auto &test:cases) {
        initialize(PSMCT32,width,height,PSMZ16);
        auto item=recipe(Layer{},PSMCT32,0x534349,PSMZ16);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (unsigned i=0;i<mesh->count;++i) {
            // Both triangles share an AABB crossing W=0. Only the second
            // one passes HiP's positive-W guard at the inclusive boundary.
            mesh->vertices[i].local[2]=i<3 ? -0.0625f : 1.f;
            mesh->vertices[i].extra={85,100,145,127};
        }
        item.source.geometry=mesh;
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=7;model->camera=model->normal=identity;
        model->camera[2]={0,0,0,1};model->camera[2][test.axis]=test.shear;
        model->camera[3]={0,0,100,0};
        model->clip={test.wrap ? 0.f : 1.f,1,2048.5f,2047.5f};
        item.source.program=std::move(model);
        const auto pixels=measure_clip_planes(item);
        need(bool(world_raster_draws)==test.submitted,"sampled HiP scissor must retain wrapping or intersecting triangles");
        need(matches_clip_visibility(pixels,test.submitted),
             "sampled HiP scissor preserves the accepted geometry in all three planes");
    }
}

void unlit_triangle_denormal_scissor_planes() {
    constexpr unsigned w=width*16,h=height*16;
    const auto render_corner=[](float x) {
        initialize(PSMCT32,w,h,PSMZ16);
        auto item=recipe(Layer{},PSMCT32,0x44454e,PSMZ16);
        item.state.ctx[0].scissor=32u|(63ull<<16)|(47ull<<48);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for (unsigned i=0;i<mesh->count;++i) {
            auto &v=mesh->vertices[i];
            v.local={x,v.uv[0],v.uv[1],1};
            v.extra={85,100,145,127};
        }
        item.source.geometry=mesh;
        auto model=std::make_shared<scene_source::WorldModelState>();
        model->program=7;model->normal=identity;
        model->camera={{{0x1p127f,0,0,0},{0.75f,0,0,0},{0,8,0,0},{32,12,400,1}}};
        model->clip={0,0,1,1};
        item.source.program=std::move(model);
        const auto pixels=measure_clip_planes(item,w,h);
        need(world_raster_draws>0,"unbounded HiP chart leaves scissor rejection to the GPU");
        return pixels;
    };
    // Input flushing maps X to [32,32.75]. Preserving the input shifts
    // the entire mesh 1.5 logical pixels beyond the left scissor edge.
    const auto flushed=render_corner(0.f),subnormal=render_corner(-0x1.8p-127f);
    need(matches_clip_visibility(flushed,true),"flushed HiP input covers all three planes");
    const bool preserved=matches_clip_visibility(subnormal,false);
    need(preserved || (subnormal==flushed),"HiP scissor preserves the GPU denormal mode in every plane");
}

void rigid_connector_ordinals() {
    const auto check=[](std::initializer_list<float> positions,std::initializer_list<unsigned> surviving,
                        bool remapped) {
        scene_source::WorldGeometry mesh;
        mesh.revision=1;mesh.topology=scene_source::WorldTopology::strip;
        mesh.count=unsigned(positions.size());
        for(unsigned i=0;i<mesh.count;++i)mesh.vertices[i].local[0]=positions.begin()[i];
        WorldMeshPack pack(mesh);
        std::vector<std::uint32_t> words(pack.size());
        pack.pack(words);
        need(pack.traits.rigid_triangles==surviving.size() && pack.traits.remapped_triangles==remapped,
             "a rigid strip stores ordinals only for a non-identity surviving prefix");
        const auto metadata=18*pack.traits.source_count;
        need(words.size()==((metadata+(remapped ? surviving.size() : 0u)+3u)&~std::size_t(3)),
             "connector metadata contains only surviving ordinals plus page alignment");
        if(remapped)need(std::equal(surviving.begin(),surviving.end(),words.begin()+metadata),
                         "compacted triangles address their original source ordinals");
    };
    check({0,0,0},{},false);
    check({0,1,2,2,2},{0},false);
    check({0,0,1,2},{1},true);
    check({0,1,2,2,3,4,0},{0,3,4},true);
}

void rigid_connector_planes() {
    using Topology=scene_source::WorldTopology;
    if(g_gpu.unlit_coverage_interlock) {
        // The connector makes the first real triangle odd. Program 8 reads
        // the original range and provides a separate color and depth oracle.
        initialize(PSMCT24,width,height,PSMZ16);
        Layer layer;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x434f4e4eull;
        layer.texels={0x10392711u,0x40713531u,0x79205241u,0x80542763u};
        layer.blend=Blend::over;layer.linear=true;layer.alpha_test=true;
        layer.reference=65;layer.alpha_fail=1;
        auto item=recipe(layer,PSMCT24,0x434f4e4e,PSMZ16);
        auto strip=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        constexpr std::array corners{0u,0u,2u,1u,4u};
        strip->count=corners.size();strip->topology=Topology::strip;
        for(unsigned i=0;i<corners.size();++i) {
            strip->vertices[i]=item.source.geometry->vertices[corners[i]];
            strip->vertices[i].extra={128,128,128,128};
        }
        item.source.geometry=strip;
        item.source.prim=(item.source.prim&~7u)|unsigned(Topology::strip);
        item.state.prim=item.source.prim;
        const auto draw=[&](unsigned program) {
            item.source.program=fixture_model(program);
            item.source.instance=0x434f4e00+program;
            return cold_and_repeated_world([&](bool) {
                ++item.source.frame;
                return measure_clip_planes(item);
            });
        };
        const auto prior=draw(8);
        const auto begin=interlock_coverage_vertices;
        const auto compact=draw(6);
        need(interlock_coverage_vertices-begin==2u*6u,"interlock skips coincident strip connectors");
        need(same_planes(prior,compact) &&
             std::ranges::any_of(compact.color,[](auto color){return color!=background;}),
             "interlock preserves winding, coverage, RGBA8, R32 and D32 after compaction");
    }
    if (!g_gpu.world_indirect) return;
    for (auto topology:{Topology::triangles,Topology::strip,Topology::fan}) {
        const auto draw=[&](bool indirect,bool empty=false) {
            g_gpu.world_indirect=indirect;
            initialize(PSMCT24,width,height,PSMZ16);
            Layer layer;layer.dx=53.f;
            auto item=recipe(layer,PSMCT24,0x434f4eu+unsigned(topology),PSMZ16);
            item.source.prim=(item.source.prim&~7u)|unsigned(topology);item.state.prim=item.source.prim;
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            mesh->topology=topology;
            const auto original=mesh->vertices;
            // The strip's first survivor has odd source parity. Its two later
            // survivors and the fan continue to address original UV/color indices.
            const std::vector<unsigned> corners=empty ? std::vector<unsigned>{0,0,0,0} : topology==Topology::triangles ?
                std::vector<unsigned>{0,0,1,0,1,2,3,4,5} : topology==Topology::strip ?
                std::vector<unsigned>{0,0,2,1,4,3} : std::vector<unsigned>{0,0,1,4,2};
            mesh->count=unsigned(corners.size());
            for (unsigned i=0;i<mesh->count;++i) {
                auto &v=mesh->vertices[i];v=original[corners[i]];
                v.local[3]=float(i+1);
                v.extra={40.f+7*i,72.f+11*i,153.f-3*i,65.f+9*i};
                v.uv={float(i)/8,1.f-float(i)/7};
            }
            item.source.geometry=mesh;
            auto model=std::make_shared<scene_source::WorldModelState>();
            model->program=6;model->camera=model->normal=identity;model->clip={0,0,0,1000000};
            item.source.program=model;
            const auto owner=queue(item);
            need((owner->mesh->rigid_triangles==0)==empty && owner->mesh->rigid_triangles*3<owner->mesh->count,
                 "identical rigid XYZ are compacted independently of W and vertex attributes");
            unlit_triangle_draws={};
            measure_world=true;
            const auto encoder=encode();
            measure_world=false;
            need((unlit_triangle_draws[indirect]>0)==!empty,"only a surviving original triangle reaches the vertex shader");
            return read_exact_planes(encoder,*SC.target().gen);
        };
        const auto direct=draw(false);
        const auto layout=std::exchange(g_gpu.paired_vertex_layout,nullptr);
        const auto indirect=draw(true);
        g_gpu.paired_vertex_layout=layout;
        need(std::ranges::count(direct.color,background)<int(width*height-16) &&
             direct==indirect,
             "rigid triangle compaction preserves direct RGBA8, R32 and D32 across list, strip and fan");
        if (topology==Topology::strip) {
            const auto empty=draw(true,true);
            need(std::ranges::all_of(empty.color,[](auto color){return color==background;}) &&
                 std::ranges::all_of(empty.depth,[](float z){return z==0.f;}) &&
                 std::ranges::all_of(empty.exact,[](auto z){return !z;}),
                 "a strip with no surviving source ordinal leaves every attachment clear");
        }
    }
}

void field_snapshot_cancellation() {
    // The Field shader composes P*V before multiplying by local coordinates.
    // Separate CPU products lose all X between 8 and 15 at this translation.
    WorldInstance node;
    auto mesh=std::make_shared<WorldMesh>();
    node.mesh=mesh;
    node.scissor={8,12,8,12};
    mesh->bounds={scene_source::Vector{9,13,0,1},scene_source::Vector{15,23,0,1}};
    WorldUniform pose{};
    pose.model=identity;
    pose.xy_kind[2]=1;
    pose.rect={640,448,448,1};pose.parameters[1]=640;
    scene_source::Camera camera{};
    camera.view=camera.projection=identity;
    camera.view[3][0]=0x1p28f;
    camera.projection[3][0]=-0x1p28f;
    auto bounds=world_sample_bounds(node,pose,camera);
    need(bounds.x<=9 && bounds.x+bounds.w>=15 && bounds.y<=13 && bounds.y+bounds.h>=23,
         "snapshot must cover the shader's visible Field quad after cancellation");
    camera.view[3][0]=64;
    camera.projection[3][0]=0;
    need(!world_sample_bounds(node,pose,camera).area(),"separated Field quad should still cull");
}

// Compare shared camera and object-specific charts in the same recording
// route. A camera move must not invalidate an otherwise immutable local pose.
void unlit_camera_planes() {
    initialize(PSMCT32,width,height,PSMZ16);
    auto item=recipe(Layer{},PSMCT32,0x43414d,PSMZ16);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
    for (unsigned i=0;i<mesh->count;++i) mesh->vertices[i].extra={78,93,156,124};
    item.source.geometry=mesh;
    auto model=std::make_shared<scene_source::WorldModelState>();
    model->program=6;model->camera=model->normal=identity;model->clip={0,0,0,1000000};
    item.source.program=std::move(model);
    const auto node=queue(item);
    const auto initial=read_exact_planes(encode(),*SC.target().gen);
    auto &target=*SC.target().gen;
    const auto &source=node->source.object;
    const auto paint=[&](const scene_source::WorldPose &pose,const WorldModelUniform &program) {
        const auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,target);
        SceneRenderPass pass;
        SceneBindings bindings;
        VisualWorldUploads uploads(g_device,encoder,0);
        const SampledWorld sample(source,pose,source.source.camera);
        need(record_world_instance(encoder,pass,bindings,*node,sample,target,
                target.color,target.depth,false,program,uploads,nullptr,false,nullptr,false) &&
             pass.finish() && uploads.finish(),"record sampled HiP chart");
        return read_exact_planes(encoder,target);
    };
    const auto &program=node->program_state();
    need(same_planes(initial,paint(source,program)),"sampled and authored HiP camera agree");
    const auto resident=node->preparation(false).uniform.slice;
    auto changed=program;
    changed.camera[3][0]=5.f;
    changed.camera[3][2]=23.f;
    const auto moved=paint(source,changed);
    const auto current=node->preparation(false).uniform.slice;
    need(resident.buffer && current.buffer==resident.buffer && current.offset==resident.offset,
         "HiP camera motion keeps the resident local pose");
    auto translated=static_cast<const scene_source::WorldPose &>(source);
    translated.model=changed.camera;
    need(initial.color!=moved.color && initial.exact!=moved.exact &&
         same_planes(moved,paint(translated,program)) && same_planes(initial,paint(source,program)),
         "shared and per-object HiP charts agree in RGBA8/R32/D32 and return to the original camera");

    // Neither a camera rejection nor a later offscreen local pose has a
    // raster reader. Crossing back to the inclusive W edge must consume the
    // current sample, not the last visible pose or the one rejected here.
    auto &preparation=node->preparation(false);
    preparation.republish(WorldDrawPreparation::pose_inputs);
    auto clipped=program;
    clipped.clip={0,0,10,8};
    auto offscreen=translated;
    offscreen.model[3][0]=200;
    need(matches_clip_visibility(paint(source,clipped),false) &&
         matches_clip_visibility(paint(offscreen,program),false) && preparation.pending_source_pose,
         "invisible HiP samples leave the source pose unprepared");
    clipped.clip[2]=9;
    need(same_planes(moved,paint(translated,clipped)) && !preparation.pending_source_pose &&
         same_planes(initial,paint(source,program)),
         "HiP reentry consumes the current pose and restores all three planes");
}

void unlit_triangle_planes() {
    field_snapshot_cancellation();
    // The native chart preserves each GPU multiply/add rounding, even on
    // FMA hosts. A changed camera must invalidate the last sampled chart.
    const scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    RigidTriangleChart chart;
    auto camera=identity,local=identity;
    camera[0][0]=1.f+0x1p-23f;camera[1][0]=-1.f;
    local[0][0]=1.f-0x1p-23f;local[0][1]=1.f;
    const auto *product=chart.sample(camera,local);
    need(product && (*product)[0][0]==0.f,"projection uses separate binary32 multiply and add");
    camera[0][0]=0x1p-80f;
    need(!chart.sample(camera,local),"uncertain transform stays on the general model shader");
    product=chart.sample(camera,identity);
    need(product && (*product)[0][0]==0x1p-80f,"identity retains small normal camera coefficients");
    camera[0][0]=std::numeric_limits<float>::denorm_min();
    need(!chart.sample(camera,identity),"device denorm mode cannot change an admitted chart");
    retained_line_clip_evidence();
    unlit_line_bounds_planes();
    unlit_triangle_clip_w_planes();
    unlit_triangle_scissor_planes();
    unlit_triangle_denormal_scissor_planes();
    if (!reference_unlit_triangles) {
        rigid_connector_ordinals();
        rigid_connector_planes();
    }
    using Topology=scene_source::WorldTopology;
    const bool supports_indirect=g_gpu.world_indirect;
    for (bool indirect:{false,true}) {
        if (indirect && !supports_indirect) continue;
        g_gpu.world_indirect=indirect;
        if(!reference_unlit_triangles)unlit_camera_planes();
        for (unsigned program:{6u,7u,9u,10u}) for (auto topology:{Topology::triangles,Topology::strip,Topology::fan}) {
            initialize(PSMCT32,width,height,PSMZ16);
            Layer layer;
            layer.z=597.f;layer.dx=37.f;layer.linear=true;
            layer.alpha_test=true;layer.reference=20;
            layer.image=at1_tim2_transfer::kNativeSourceBit|0x5249474944ull;
            layer.texels={0xf17653a2u,0x6895ef92u,0x8bde538du,0xf9bf82e2u};
            auto item=recipe(layer,PSMCT32,0x5249+32*program+unsigned(topology),PSMZ16);
            item.source.prim=(item.source.prim&~7u)|unsigned(topology);
            if (program==7 || program==9) item.source.prim&=~8u;
            item.state.prim=item.source.prim;
            item.source.uv_transform={-.875f,1.4375f,1.125f,-.1875f};
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            mesh->topology=topology;
            if (topology!=Topology::triangles) {
                mesh->count=4;
                const auto quad=mesh->vertices;
                mesh->vertices[2]=topology==Topology::strip ? quad[2] : quad[4];
                mesh->vertices[3]=topology==Topology::strip ? quad[4] : quad[2];
            }
            for (unsigned i=0;i<mesh->count;++i) {
                auto &v=mesh->vertices[i];
                v.local[0]+=.1875f;v.local[1]+=.3125f;
                v.local[2]+=.5f*i;
                v.extra={i%2 ? -17.9375f : float(i*9)+27.125f,280.75f-i*11,93.f+i*7,40.f+i*23.5f};
                v.q=1.f+.03125f*i;
            }
            item.source.geometry=mesh;
            auto model=std::make_shared<scene_source::WorldModelState>();
            model->program=program;model->camera=model->normal=identity;
            model->camera[0][3]=.0009765625f;model->camera[1][3]=.00048828125f;
            model->clip={0,0,0,1000000};model->color={.625f,1.25f,.75f,1.125f};
            model->eye={.34375f,-.21875f,0,0};
            item.source.program=std::move(model);
            queue(item);
            unlit_triangle_draws={};
            measure_world=true;
            const auto encoder=encode();
            measure_world=false;
            auto &target=*SC.target().gen;
            const auto pixels=read_exact_planes(encoder,target);
            need(unlit_triangle_draws[indirect]>0,"expected unlit triangle vertex entry was executed");
            need(std::ranges::count(pixels.color,background)<int(width*height-16) &&
                 std::ranges::any_of(pixels.exact,[](auto value){return value!=0;}),
                 "unlit HiP triangle covers color and depth pixels");
            std::printf("UNLIT_TRIANGLE program=%u topology=%u indirect=%d",program,unsigned(topology),indirect);
            const auto print_plane=[](const char *name,const auto &words) {
                const auto bytes=std::as_bytes(std::span(words));
                const auto digest=::at1::identity::sha256({reinterpret_cast<const std::uint8_t *>(bytes.data()),bytes.size()});
                std::printf(" %s=",name);
                for (auto byte:digest) std::printf("%02x",unsigned(byte));
            };
            print_plane("rgba8",pixels.color);print_plane("r32",pixels.exact);print_plane("d32",pixels.depth);
            std::putchar('\n');
        }
    }
    g_gpu.world_indirect=supports_indirect;
}

void map_ordered_feedback(bool benchmark_feedback=false) {
    if (!benchmark_feedback) check_triangle_slices();
    struct LayerValue { unsigned color,z; int dx,dy; };
    constexpr LayerValue layers[]{
        {0xc12525e0u,400,0,0},
        {0x3fca0473u,450,6,2}, // alpha 63: FB_ONLY or depth write at threshold
        {0x400082e7u,425,-3,8}, // alpha 64: straddles the three low thresholds
        {0xb4ffff00u,424,7,-2}, // depth reject in shared covered areas
        {0xd304d020u,425,4,0}, // later primitive at equal Z
        {0x000b91cdu,426,-1,-3}, // zero alpha writes Z at AREF=0 even when CT24 color is a no-op
    };
    // The timing controls keep raster geometry, material and color fixed.
    // Only the incoming plane changes from exact equality to all occluded.
    constexpr unsigned visibility_depth=450;
    const auto ordered_pipeline=g_gpu.map_ordered_pipeline;
    const auto unlit_pipeline=g_gpu.unlit_ordered_pipeline;
    const bool local=g_gpu.map_ordered_local;
    const auto gather=g_gpu.world_feedback_gather;
    const auto stock_gather=g_gpu.world_feedback_gather_stock;
    const bool local_supported=g_native_color_state &&
        at1VkDeviceHasFeature(g_device,At1VkFeatureName_OrderedColorAttachmentRead) &&
        at1VkDeviceHasFeature(g_device,At1VkFeatureName_IndependentBlend);
    const bool supported=at1VkDeviceHasOrderedFragmentInterlock(g_device) || local_supported;
    need(local==local_supported,"World prefers ordered local reads independently of Field interlock");
    need(!supported || ordered_pipeline,"a device advertising ordered support must compile the map pipeline");
    if (benchmark_feedback) {
        auto info=At1VkDeviceInfo{};
        need(at1VkDeviceGetInfo(g_device,&info)==At1VkStatus_Success,"query map benchmark device identity");
        std::printf("MAP_FEEDBACK_DEVICE device_type=%u vendor_id=%u device_id=%u interlock=%u local_read=%u\n",
            unsigned(info.deviceType),info.vendorID,info.deviceID,
            unsigned(at1VkDeviceHasOrderedFragmentInterlock(g_device)),unsigned(local));
    }
    if (!at1VkDeviceHasOrderedFragmentInterlock(g_device))
        std::puts("SKIP fragment interlock: device lacks ordered fragment interlock.");
    if (!supported) std::puts("SKIP ordered map feedback: no eligible device feature; checking portable pixels.");
    for (const bool additional_equation:{false,true})
    for (const bool paletted:{false,true})
    for (const unsigned format:{PSMCT24,PSMCT32}) for (const unsigned zfmt:{PSMZ16,PSMZ16S}) {
        if (benchmark_feedback && (additional_equation || !paletted || format!=PSMCT24 || zfmt!=PSMZ16)) continue;
        const bool series=paletted && format==PSMCT32 && zfmt==PSMZ16S;
        const unsigned meshes=series ? 4u : 1u;
        // Fully protected color lanes are legal on the ordered route. A
        // signed source may also supply a constant greater than 0x80.
        const bool masked_reverse=additional_equation && !paletted && format==PSMCT32 && zfmt==PSMZ16S;
        const bool fixed_difference=additional_equation && paletted && format==PSMCT32 && zfmt==PSMZ16;
        if (additional_equation && !masked_reverse && !fixed_difference) continue;
        const unsigned frame_mask=masked_reverse ? 0xff00ff00u : 0u;
        const auto blend=masked_reverse ? Blend::reverse_over : fixed_difference ? Blend::difference : Blend::over;
        // The equal-depth pair and the FB_ONLY layers straddle different AREFs.
        // Leave the separate fork/resume control at its original threshold.
        const unsigned aref=series ? 64 : paletted ? 193 : format==PSMCT32 ? 65 : zfmt==PSMZ16 ? 63 : 0;
        const auto render_map=[&](bool ordered,bool pause_device=false,bool fold=false,bool mixed=false,bool unpaired=false,
                                  std::array<unsigned,2> extent={width,height},int sampler_case=-1,bool sparse_tiles=false,
                                  unsigned incoming_z=0) {
            initialize(format,extent[0],extent[1],zfmt);
            g_gpu.map_ordered_pipeline=ordered ? ordered_pipeline : nullptr;
            g_gpu.unlit_ordered_pipeline=ordered ? unlit_pipeline : nullptr;
            g_gpu.world_feedback_gather=fold ? gather : nullptr;
            Layer material;material.blend=blend;
            material.alpha_test=true;material.alpha_fail=1;material.reference=aref;
            auto item=recipe(material,format,0x514d,zfmt);
            item.state.ctx[0].frame|=std::uint64_t(frame_mask)<<32;
            if (fixed_difference) item.state.ctx[0].alpha|=(2u<<4)|(197ull<<32);
            if (paletted) {
                constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x50434d4157ull;
                constexpr auto palette=image+1;
                // The ordinary PSMT4 texture path must shade the same alpha
                // values. Index 7 modulates each model channel by 128/128.
                constexpr std::array<std::uint8_t,4> indices{0x77,0x77,0x77,0x77};
                constexpr auto entries=[] {
                    std::array<unsigned,16> values{};
                    values[7]=0x80808080u;
                    return values;
                }();
                std::array<std::uint8_t,4> pattern{0x32,0x76,0xba,0xfe};
                auto colors=entries;
                if (sampler_case>=0)for (unsigned i=0;i<colors.size();++i)
                    colors[i]=((224-7*i)<<24)|(i*0x0d0409u);
                gpu::publish_image({{image,0,0},4,2,PSMT4,sampler_case<0 ? indices : pattern});
                gpu::publish_image({{palette,0,0},16,1,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(colors.data()),sizeof colors}});
                item.source.prim|=16u;
                item.source.image_source={image,0,0};
                item.source.palette_source={{palette,0,0},0,16,0,0,scene_source::PaletteSource::Order::linear};
                item.state.prim=item.source.prim;
                auto &ctx=item.state.ctx[0];
                ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT4)<<20)|(2ull<<26)|(1ull<<30)|(1ull<<34);
                ctx.clamp=1u|(1u<<2);
                if (sampler_case>=0) {
                    ctx.clamp=(sampler_case&15)|(1ull<<4)|(2ull<<14)|(1ull<<24);
                    ctx.tex1=sampler_case>=16 ? (1u<<5)|(1u<<6) : 0u;
                    item.source.uv_transform={4,-3,-1.1875f,1.6875f};
                }
            }
            // Distinct non-provoking colors exercise flat shading for both
            // an attribute-only program and one that must evaluate lighting.
            const bool flat=!paletted && zfmt==PSMZ16;
            const bool modulated=flat && format==PSMCT32;
            if (flat) { item.source.prim&=~8u;item.state.prim=item.source.prim; }
            auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            const auto corner=geometry->vertices;
            geometry->count=3*std::size(layers);
            geometry->vertices.resize(geometry->count);
            for (unsigned primitive=0;primitive<std::size(layers);++primitive) for(unsigned i=0;i<3;++i) {
                auto &vertex=geometry->vertices[3*primitive+i];
                vertex=corner[i];
                if (sparse_tiles) {
                    // The clipped/padded bounding rectangles remain stable
                    // across consecutive tiles. Three overlapping triangles
                    // reach each band; none reaches both bands.
                    vertex.local[0]=i==1 ? 63.96875f : .03125f;
                    vertex.local[1]=primitive<3 ? (i==2 ? 23.f : .03125f) : (i==2 ? 47.96875f : 25.f);
                } else if (!series) {
                    vertex.local[0]+=layers[primitive].dx;
                    vertex.local[1]+=layers[primitive].dy;
                }
                vertex.local[2]=benchmark_feedback && incoming_z ? visibility_depth : layers[primitive].z;
                // Half weight on the first joint translates the model. The
                // other half exercises its separately bound normal prefix.
                if (masked_reverse) {
                    vertex.q=0.f;
                    vertex.local[3]=.5f;
                    vertex.normal={1,0,0,0};
                }
                if (fixed_difference) {
                    const int slope=(primitive%2) ? -11 : 11;
                    vertex.local[2]+=65092+(i==1 ? 48*slope : 0);
                }
                const auto color=flat && i!=2 ? 0x034d1239u : layers[primitive].color;
                const float scale=modulated ? 2.f : 1.f;
                vertex.extra={float(color&255u)*scale,float((color>>8)&255u)*scale,
                    float((color>>16)&255u)*scale,float(color>>24)*scale};
            }
            auto model=std::make_shared<scene_source::WorldModelState>();
            model->program=modulated ? 9u : flat ? 1u : 6u;model->camera=model->normal=identity;
            model->clip={0,0,0,1000000};model->color.fill(modulated ? 0.5f : 1.f);
            if (flat && !modulated) model->light_color[3]={1,1,1,0};
            if (masked_reverse) {
                model->program=5;
                auto skin=std::make_shared<scene_source::WorldSkin>();
                skin->matrices[0]=identity;
                skin->matrices[0][3]={4,2,128,1};
                model->skin=std::move(skin);
                model->normal={};
                model->lights[0]={1,0,0,0};
                model->light_color[0]={1,1,1,0};
                const scene_source::WorldNormalPrefix row{0.f,{1,0,0,0}};
                geometry->normal_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
                    std::vector<scene_source::WorldNormalPrefix>(geometry->count,row));
            }
            item.source.program=std::move(model); item.source.geometry=std::move(geometry);
            const auto draw_screen_layers=[&](unsigned x,unsigned depth) {
                Layer ink;
                ink.image=at1_tim2_transfer::kNativeSourceBit|0x50434d415bull;
                ink.texels={0x20403090u,0xa0ae5040u,0x904040b0u,0x60909090u};
                publish(ink);
                auto state=item.state;state.prim=0x153;
                auto &context=state.ctx[0];
                context.tex0=(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
                context.clamp=1u|(1u<<2);
                const ::at1::hud_source::TextureSource texture{context.tex0,{ink.image,0,0}};
                for (unsigned i=0;i<4;++i) {
                    std::array<Vertex,3> vertices{};
                    for (unsigned j=0;j<vertices.size();++j) {
                        auto &v=vertices[j];
                        v.x=(x+(j==1 ? 17u : 0u))*16;v.y=(3u+(j==2 ? 19u : 0u))*16;
                        v.z=depth+i*5+unsigned(j==1)*3u;v.q=1.f;
                        v.u=j==1 ? 32u : 0u;v.v=j==2 ? 32u : 0u;
                        v.r=96+i*10;v.g=151-i*11;v.b=94;v.a=128;
                    }
                    ++ps2::renderer::g_setup_generation;
                    gpu::draw(state,vertices.data(),vertices.size(),texture);
                }
                gpu::flush_all();
            };
            const auto first_source=item.source;
            const auto record_source=[&](bool repeated) {
                item.source=first_source;
                if(repeated)++item.source.frame;
                if (mixed) {
                    queue(item); // open a retained tape before the first Screen batch
                    ++item.source.resource;
                    ++item.source.instance;
                    draw_screen_layers(4,225);
                }
                for (unsigned mesh=0;mesh<meshes;++mesh) {
                    if (series && mesh==2) {
                        Layer middle;middle.x=55;middle.y=37;middle.w=5;middle.h=5;middle.z=900;
                        auto ordinary=recipe(middle,format,0x514c,zfmt);
                        queue(ordinary);
                    }
                    queue(item);
                    ++item.source.resource;
                    ++item.source.instance;
                }
                if (mixed) draw_screen_layers(10,419);
                // The explicit wait and subsequent observation are fixture-only.
                // Drain initialization so its completion cannot enter this sample.
                if (benchmark_feedback) fence();
                const auto start=std::chrono::steady_clock::now();
                request_pc_readback();
                hw::scene_prepare();
                const auto enc=at1VkBeginEncoding(g_device);
                BattleGpuWork work;
                auto *prior_work=battle_gpu_work;
                if (benchmark_feedback) battle_gpu_work=&work;
                clear(enc,*SC.target().gen,background,incoming_z);
                clear_retained_fixture(*SC.target().gen,background);
                // Model a target whose current integer plane cannot be replaced
                // by a hardware D32 compare in the ordinary effect path.
                if (!ordered || unpaired) SC.target().gen->depth_owner->exact_float_view=false;
                world_feedback_gathers=world_stock_feedback_gathers=world_color_copies=world_depth_copies=world_passes=world_field_passes=0;
                world_local_feedback_passes=world_stock_feedback_draws=world_repeat_over_draws=0;
                world_fold_pixels=0;
                drew_general_map_feedback=false;
                const auto prior_interlock_draws=interlock_storage_draws;
                measure_world=true;
                if (pause_device) {
                    using Clock=std::chrono::steady_clock;
                    need(hw::scene_plan_until(~0u,{},Clock::time_point::max()),"plan map source tape");
                    // Count distinct map meshes, excluding the unrelated
                    // draw inserted between them and any non-World work.
                    std::array<bool,4> logical{};
                    const auto observe=[&](const auto &node) {
                        const auto id=node->source.object.instance;
                        if (id<first_source.instance || id-first_source.instance>=meshes) return;
                        auto &seen=logical.at(id-first_source.instance);
                        need(!seen,"do not consume a retained map mesh twice");
                        seen=true;
                    };
                    const auto visit=[&](const auto &op) {
                        if (!op.world) return;
                        if constexpr (requires { op.for_each_world(observe); }) op.for_each_world(observe);
                        else observe(op.world);
                    };
                    while (hw::scene_pending()) {
                        const auto before=LV.cursor;
                        if (hw::scene_has_logical_prefix()) {
                            hw::scene_encode(nullptr,~0u);
                            need(!hw::scene_encoded_work(),"retained map prefix does not record device work");
                            for(auto i=before;i<LV.cursor;++i)visit(LV.ops[i]);
                        } else {
                            need(!hw::scene_encode(nullptr,~0u) && LV.cursor==before,
                                "physical map readers wait at the ordered frontier");
                            hw::scene_encode(enc,~0u,{},Clock::time_point::min());
                        }
                        need(LV.cursor>before,"advance map FIFO without reapplying any operation");
                    }
                    need(std::count(logical.begin(),logical.end(),true)>=int(meshes)-1,
                         "consume retained map meshes while device recording is unavailable");
                } else hw::scene_encode(enc,~0u);
                measure_world=false;
                if (mixed) {
                    const auto &scene=SC.target().gen->pending_visual;
                    unsigned batches=0;
                    if(scene)for(const auto &wave:scene->geometry->fields)batches+=unsigned(wave.batches.size());
                    need(scene && batches==2,"both Screen batches remain ordered across the intervening map mesh");
                }
                auto read_encoder=enc;
                if (benchmark_feedback) {
                    const auto recorded=std::chrono::steady_clock::now();
                    submit(enc);
                    fence();
                    const auto completed=std::chrono::steady_clock::now();
                    battle_gpu_work=prior_work;
                    const auto storage_draws=interlock_storage_draws-prior_interlock_draws;
                    const char *route=storage_draws ? "pixel-interlock" : world_local_feedback_passes ?
                        "ordered-local-read" : world_feedback_gathers ? "gather-fold" : "snapshot";
                    need(ordered==bool(storage_draws || world_local_feedback_passes),
                         "ordered benchmark requires an observed ordered draw, not a fallback timing");
                    need(!fold || world_feedback_gathers>1,"tiled benchmark must execute gather/fold");
                    std::printf("MAP_FEEDBACK mode=%s route=%s submit=%llu passes=%llu draws=%llu indirect_calls=%llu "
                        "dispatches=%llu workgroups=%llu gathers=%u copies=%llu copy_bytes=%llu fold_pixels=%llu storage_draws=%llu local_passes=%u "
                        "record_ms=%.6f complete_ms=%.6f initial_z=%u\n",
                        ordered ? "ordered" : fold ? "tiled" : "reference",route,
                        static_cast<unsigned long long>(last_submission),
                        static_cast<unsigned long long>(work.passes),static_cast<unsigned long long>(work.direct_draws),
                        static_cast<unsigned long long>(work.indirect_calls),
                        static_cast<unsigned long long>(work.dispatches),static_cast<unsigned long long>(work.workgroups),world_feedback_gathers,
                        static_cast<unsigned long long>(work.image_copies),
                        static_cast<unsigned long long>(work.attachment_copy_bytes),
                        static_cast<unsigned long long>(world_fold_pixels),static_cast<unsigned long long>(storage_draws),
                        world_local_feedback_passes,
                        std::chrono::duration<double,std::milli>(recorded-start).count(),
                        std::chrono::duration<double,std::milli>(completed-start).count(),incoming_z);
                    read_encoder=at1VkBeginEncoding(g_device);
                }
                auto pixels=read(read_encoder,SC.target().gen->color,SC.target().gen->depth,extent[0],extent[1],SC.target().gen->depth_owner->integer);
                if (!pause_device && !fold && (ordered || !ordered_pipeline) && series)
                    check_map_feedback_target_changes(item,pixels);
                return pixels;
            };
            if(!benchmark_feedback && ordered && sampler_case>=0)
                return cold_and_repeated_world(record_source);
            return record_source(false);
        };
        if (benchmark_feedback) {
            struct Mode { bool ordered,fold; };
            std::vector<Mode> modes{{false,false}};
            if (gather) modes.push_back({false,true});
            else std::puts("SKIP tiled map benchmark: gather pipeline is absent; rerun with AT1_VK_PIXEL_INTERLOCK=0.");
            if (ordered_pipeline) modes.push_back({true,false});
            else std::puts("SKIP ordered map benchmark: no active ordered pipeline.");
            const auto render=[&](Mode mode,unsigned initial) {
                return render_map(mode.ordered,false,mode.fold,false,false,{3200,1800},-1,false,initial);
            };
            const std::array<unsigned,3> cohort{0u,visibility_depth,visibility_depth+1};
            const auto digest=[](const char *name,const auto &plane,unsigned initial) {
                const auto bytes=std::as_bytes(std::span(plane));
                const auto hash=::at1::identity::sha256({reinterpret_cast<const std::uint8_t *>(bytes.data()),bytes.size()});
                std::printf("MAP_FEEDBACK_PIXELS %s=",name);
                for (auto byte:hash) std::printf("%02x",static_cast<unsigned>(byte));
                std::printf(" initial_z=%u\n",initial);
            };
            // The first reference round supplies independent per-draw pixels.
            // Rotate both route and visibility order for five warm rounds.
            std::array<Pixels,3> first;
            for (unsigned round=0;round<6;++round) for (unsigned route=0;route<modes.size();++route) {
                const auto mode_index=(round+route)%modes.size();
                for (unsigned slot=0;slot<cohort.size();++slot) {
                    const auto i=(round+slot)%cohort.size();
                    auto next=render(modes[mode_index],cohort[i]);
                    if (!round && !mode_index) first[i]=std::move(next);
                    else need(first[i]==next,
                              "every feedback route preserves reference RGBA8/R32/D32 on every repeat");
                }
            }
            for (unsigned i=0;i<cohort.size();++i) {
                if(i) {
                    const auto &pixels=first[i];
                    const auto changed=std::ranges::any_of(pixels.color,[](unsigned rgba){return rgba!=background;});
                    need(changed==(i==1) &&
                         std::ranges::all_of(pixels.exact,[=](unsigned z){return z==cohort[i];}) &&
                         std::ranges::all_of(pixels.depth,[=](float z){return z==float(cohort[i])*depth_unit;}),
                         "map benchmark equality/occlusion controls have the intended visible effect");
                }
                digest("rgba8",first[i].color,cohort[i]);
                digest("r32",first[i].exact,cohort[i]);
                digest("d32",first[i].depth,cohort[i]);
            }
            g_gpu.world_feedback_gather=gather;
            g_gpu.map_ordered_pipeline=ordered_pipeline;
            g_gpu.unlit_ordered_pipeline=unlit_pipeline;
            std::puts("PASS map feedback benchmark: observed routes match reference color and both depth planes.");
            at1VkFinishQueueTiming(g_device);
            return;
        }
        const auto baseline=render_map(false);
        const auto baseline_passes=world_passes,baseline_copies=world_color_copies+world_depth_copies;
        // A common GPU bug in the reference and specialized path must not make
        // this pass. Compute coverage at each pixel center, ordered signed
        // blending and raw depth independently from the renderer. The triangle
        // hypotenuse does not cross a sample center for these integer offsets.
        for (int y=0;y<int(height);++y) for (int x=0;x<int(width);++x) {
            unsigned value=background,z=0;
            for (unsigned mesh=0;mesh<meshes;++mesh) {
                if (series && mesh==2 && x>=55 && x<60 && y>=37 && y<42) {
                    value=format==PSMCT24 ? (value&0xff000000u)|0x00684828u : 0x80684828u;
                    z=900;
                }
                for (unsigned i=0;i<std::size(layers);++i) {
                    const auto layer=layers[i];
                    const int u=2*(x-8-(series?0:layer.dx)-(masked_reverse?2:0))+1;
                    const int v=2*(y-4-(series?0:layer.dy)-(masked_reverse?1:0))+1;
                    unsigned source_z=layer.z+(masked_reverse?64u:0u);
                    if (fixed_difference) {
                        const int slope=(i%2) ? -11 : 11;
                        source_z=std::min(65535,65092+int(layer.z)+int(std::floor(0.5*u*slope)));
                    }
                    if (u<0 || v<0 || 40*u+48*v>=2*48*40 || source_z<z) continue;
                    const unsigned alpha=layer.color>>24;
                    unsigned result=format==PSMCT24 ? value&0xff000000u : alpha<<24;
                    for (unsigned shift:{0u,8u,16u}) {
                        const int source=(layer.color>>shift)&255u,destination=(value>>shift)&255u;
                        const int mixed=masked_reverse ? source+(((destination-source)*int(alpha))>>7) :
                            fixed_difference ? ((source-destination)*197)>>7 :
                            destination+(((source-destination)*int(alpha))>>7);
                        result|=unsigned(std::clamp(mixed,0,255))<<shift;
                    }
                    value=(result&~frame_mask)|(value&frame_mask);
                    if (alpha>=aref) z=source_z;
                }
            }
            const auto at=y*width+x;
            if (baseline.color[at]!=value || baseline.exact[at]!=z || baseline.depth[at]!=float(z)*depth_unit) {
                std::cerr<<"map feedback oracle at ("<<x<<','<<y<<"), AREF="<<aref
                    <<": expected RGBA "<<std::hex<<value<<", got "<<baseline.color[at]<<std::dec
                    <<"; expected Z "<<z<<", got "<<baseline.exact[at]<<", D32 "<<baseline.depth[at]<<'\n';
                throw std::runtime_error("map raster disagrees with ordered RGBA/R32/D32 oracle");
            }
        }
        // Portable gather handles its own source-over subset; its original
        // eight cases below exercise that owner with real gather/fold work.
        if (gather && !additional_equation) {
            const auto folded=render_map(false,false,true);
            need(world_feedback_gathers,"exercise portable World feedback gather");
            need(!stock_gather || world_stock_feedback_gathers,"execute the stock gather for proven level-zero materials");
            need(same_planes(folded,baseline),"folded map feedback preserves RGBA, R32 and D32 at every pixel");
            std::cout<<"Map World passes "<<baseline_passes<<" -> "<<world_passes+2*world_feedback_gathers
                <<" ("<<world_feedback_gathers<<" gather/fold pairs), feedback copies "<<baseline_copies<<" -> "
                <<world_color_copies+world_depth_copies<<'\n';
        }
        if (gather && !additional_equation && paletted && format==PSMCT24 && zfmt==PSMZ16) {
            // The strongest source depth is 450. Alpha 63 fails depth
            // AREF 193, but still blends color at equal depth.
            for (const unsigned incoming:{450u,451u}) {
                const auto reference=render_map(false,false,false,false,false,{width,height},-1,false,incoming);
                const auto actual=render_map(false,false,true,false,false,{width,height},-1,false,incoming);
                need(world_feedback_gathers && actual==reference,
                    "gather with incoming occlusion preserves RGBA8/R32/D32");
                need(std::ranges::all_of(actual.exact,[=](unsigned z){return z==incoming;}) &&
                     std::ranges::all_of(actual.depth,[=](float z){return z==float(incoming)*depth_unit;}),
                    "occluded and FB_ONLY fragments preserve both incoming depth planes");
                const bool changed=std::ranges::any_of(actual.color,[](unsigned rgba){return rgba!=background;});
                need(changed==(incoming==450u),"gather keeps GEQUAL equality but not strictly occluded color");
            }
        }
        if (gather && stock_gather && !additional_equation && paletted && format==PSMCT24 && zfmt==PSMZ16) {
            // Prove the compact sampler on every address mode, negative UVs,
            // and point/bilinear alpha boundaries against both the general
            // gather and the ordered per-primitive snapshot reference.
            bool different=false;
            for (int address=0;address<32;++address) {
                const auto reference=render_map(false,false,false,false,false,{width,height},address);
                const auto tested=render_map(false,false,true,false,false,{width,height},address);
                need(world_stock_feedback_gathers && tested==reference,
                    "stock gather addressing preserves every RGBA8/R32/D32 sample");
                g_gpu.world_feedback_gather_stock=nullptr;
                const auto general=render_map(false,false,true,false,false,{width,height},address);
                g_gpu.world_feedback_gather_stock=stock_gather;
                need(world_feedback_gathers && !world_stock_feedback_gathers && general==tested,
                    "stock and general gathers agree at exact filtered alpha thresholds");
                different|=tested.color!=baseline.color;
            }
            need(different,"patterned gather must differ from the uniform texture control");
        }
        if (gather && paletted && format==PSMCT24 && zfmt==PSMZ16) {
            // Six projected footprints exceed the shared 32 MiB page at
            // this scale. Exercise both sides of each interior tile seam.
            const auto reference=render_map(false,false,false,false,false,{3200,1800});
            const auto copies=world_color_copies+world_depth_copies;
            const auto tiled=render_map(false,false,true,false,false,{3200,1800});
            need(world_feedback_gathers>=2 && world_color_copies+world_depth_copies<copies,
                "oversized map overlap consumes tiled scratch and removes feedback copies");
            // The triangles' original full-width boxes fold 5,146,648
            // pixel positions across these eight bands at this resolution.
            need(world_fold_pixels<4600000,"limit tiled fold to the triangles' covered intervals");
            need(tiled==reference,
                "tiled map feedback preserves every RGBA8, R32 and D32 sample");
            std::cout<<"3200x1800 map feedback: "<<world_feedback_gathers<<" tile gathers, copies "<<copies<<" -> "
                <<world_color_copies+world_depth_copies<<'\n';

            // With six full-width scratch slots the QHD fixed grid needs
            // six gather/fold pairs. Only three slots in each outer band are
            // used; exact joins can remove pairs without touching the gap.
            constexpr std::array<unsigned,2> qhd{2560,1440};
            const auto sparse_reference=render_map(false,false,false,false,false,qhd,-1,true);
            const auto sparse_fold=render_map(false,false,true,false,false,qhd,-1,true);
            const auto half=qhd[0]*qhd[1]/2;
            const auto written=[](auto z){return z!=0;};
            need(std::ranges::any_of(std::span(sparse_reference.exact).first(half),written) &&
                 std::ranges::any_of(std::span(sparse_reference.exact).last(half),written),
                 "both disjoint QHD bands contribute ordered depth");
            need(world_feedback_gathers>0 && world_feedback_gathers<6 && sparse_fold==sparse_reference,
                 "joined World tiles remove gather/fold pairs without changing RGBA8, R32 or D32");
            need(world_fold_pixels<std::uint64_t(qhd[0])*qhd[1],
                 "clipped triangle hulls reduce fold area after exact tile joins");
            std::cout<<"QHD sparse World feedback: "<<world_feedback_gathers<<" gather/fold pairs, "
                <<world_fold_pixels<<" fold pixels, exact RGBA8/R32/D32\n";
        }
        if (series) {
            const auto resumed=render_map(false,true);
            need(same_planes(resumed,baseline),"map metadata ahead of device admission preserves RGBA, R32 and D32");
        }
        if (gather && paletted && format==PSMCT24 && zfmt==PSMZ16S) {
            const auto mixed=render_map(false,false,false,true);
            const auto interleaved=render_map(false,false,true,true);
            need(world_field_passes && world_feedback_gathers,"interleave resident World folds with gathered Screen samples");
            need(same_planes(interleaved,mixed),"interleaved World fold preserves every pending Screen sample and final plane");
        }
        if (ordered_pipeline) {
            const auto actual=render_map(true);
            need(drew_general_map_feedback || world_stock_feedback_draws,"expected an actual draw using an ordered feedback pipeline");
            if (local) {
                need(world_local_feedback_passes && world_stock_feedback_draws,"exercise stock ordered color-attachment reads");
                std::cout<<"Map ordered local passes "<<baseline_passes<<" -> "<<world_passes
                    <<", feedback copies "<<baseline_copies<<" -> "<<world_color_copies+world_depth_copies<<'\n';
            }
            need(actual.color==baseline.color && actual.exact==baseline.exact,
                 "ordered feedback preserves every RGBA8 and raw integer depth bit");
            need(same_d32(actual,baseline),"ordered feedback preserves every D32 bit");
            if (!additional_equation && paletted && format==PSMCT24 && zfmt==PSMZ16) {
                // Compare every WMS/WMT pair with asymmetric indexed taps.
                // Half-texel crossings at negative ST exercise exact AREF as
                // well as RGB feedback, under point and bilinear filtering.
                bool different=false;
                for(int address=0;address<32;++address) {
                    const auto shared_before=paired_repeat_draws[2],prepared_before=prepared_vertex_draws[2];
                    const auto tested=render_map(true,false,false,false,false,{width,height},address);
                    if (local && g_gpu.paired_roster_layout && g_gpu.world_indirect && g_gpu.pc_dual_source)
                        need((paired_repeat_draws[2]!=shared_before)==(address==16),
                             "shared paired pipeline handles the exact signed repeat contract");
                    if (g_gpu.paired_vertex_layout && g_gpu.world_indirect && g_gpu.pc_dual_source && g_gpu.map_ordered_local)
                        need((prepared_vertex_draws[2]!=prepared_before)==(address==16),
                             "the prepared vertex buffer executes the admitted material mode");
                    need(world_stock_feedback_draws,"sampled ordered stock map material was drawn");
                    need(bool(world_repeat_over_draws)==(address==16 && g_gpu.unlit_ordered_repeat_over),
                        "only exact bilinear repeat draws select an available signed source-over program");
                    const auto stock=std::exchange(g_gpu.map_ordered_stock,nullptr);
                    const auto unlit_stock=std::exchange(g_gpu.unlit_ordered_stock,nullptr);
                    const auto general=render_map(true,false,false,false,false,{width,height},address);
                    g_gpu.map_ordered_stock=stock;
                    g_gpu.unlit_ordered_stock=unlit_stock;
                    need(drew_general_map_feedback && tested==general,"ordered stock texture addressing must preserve every color and depth word");
                    different|=tested.color!=actual.color;
                }
                need(different,"patterned map feedback must differ from the uniform control");
            }
            if (series) {
                const auto stock=std::exchange(g_gpu.map_ordered_stock,nullptr);
                const auto unlit_stock=std::exchange(g_gpu.unlit_ordered_stock,nullptr);
                const auto general=render_map(true);
                g_gpu.map_ordered_stock=stock;
                g_gpu.unlit_ordered_stock=unlit_stock;
                need(drew_general_map_feedback && !world_stock_feedback_draws && general==actual,
                    "general and stock ordered attachments agree at every pixel");
                const auto independent_depth=render_map(true,false,false,false,true);
                need(!drew_general_map_feedback && !world_stock_feedback_draws && independent_depth==baseline,
                    "ordered attachment feedback keeps the ordinary path for independent D32 and raw depth");
            }
        }
        std::cout<<"PASS modeled map signed overlap/FB_ONLY RGBA8 D32 R32, format="<<format
            <<" z="<<zfmt<<" psmt4="<<paletted<<" meshes="<<meshes<<" AREF="<<aref
            <<" route="<<(!ordered_pipeline ? "portable" : local ? "ordered-local-read" : "fragment-interlock")<<'\n';
    }
    g_gpu.map_ordered_pipeline=ordered_pipeline;
    g_gpu.unlit_ordered_pipeline=unlit_pipeline;
    g_gpu.world_feedback_gather=gather;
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
            if (fail==2) {layer.alpha_compare=AlphaTest::at_most;layer.reference=128;}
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

// A map span crosses both storage and attachment depth. An ordinary
// writer must occlude the next ordered layer, while a read-only overlay
// must preserve both planes even if it is nearer than that layer.
void interlock_map_span_pixels() {
    if(!g_gpu.map_interlock_mrt || !g_gpu.unlit_coverage_interlock ||
       !g_gpu.pc_dual_source || !g_gpu.world_indirect)return;
    const auto run=[](unsigned program) {
        initialize(PSMCT24,width,height,PSMZ16);
        const auto before=opaque_repeat_attachment_draws;
        const auto ordered=interlock_coverage_draws;
        for(unsigned i=0;i<4;++i) {
            Layer layer;
            const bool coverage=i==0 || i==3;
            layer.z=std::array{100.f,180.f,250.f,150.f}[i];
            layer.zwrite=i!=2;
            if(i==1)layer.w*=.5f;
            if(coverage) {
                layer.blend=Blend::over;layer.alpha_test=true;layer.alpha_fail=1;
            }
            auto item=recipe(layer,PSMCT24,0x71a0+i,PSMZ16);
            item.source.program=fixture_model(program);
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            for(auto &v:mesh->vertices)
                v.extra={float(80+8*i),64,33,coverage && v.uv[1]==0.f ? 32.f : 96.f};
            item.source.geometry=mesh;
            queue(item);
        }
        measure_world=true;
        const auto enc=encode();
        measure_world=false;
        if(program==6) {
            need(interlock_coverage_draws==ordered+2,"ordered layers bracket native map surfaces");
            need(opaque_repeat_attachment_draws[3]>before[3] && opaque_repeat_attachment_draws[0]>before[0],
                 "native map writer and read-only overlay keep paired depth");
            need(!SC.target().gen->depth_owner->integer_pending(),"no stale raw Z after the ordered span");
        }
        return read_exact_planes(enc,*SC.target().gen);
    };
    const auto reference=run(8),actual=run(6);
    need(same_planes(reference,actual),"interleaved map materials preserve RGBA8 and both depth planes");
    need(std::ranges::count(actual.exact,180u)>0 && std::ranges::count(actual.exact,150u)>0 &&
         std::ranges::count(actual.exact,250u)==0,"foreground occludes, overlay preserves depth");
}

void disjoint_model_coverage_pixels() {
    constexpr std::array<float,9> positions{5,5,14,24,34,44,54,24,24};
    const auto run=[&](unsigned format,bool joined,unsigned depth_format,unsigned compare=3) {
        initialize(format,width,height,depth_format);
        Layer material;
        material.blend=Blend::over;material.alpha_test=true;material.alpha_fail=1;
        material.compare=compare;material.w=6;material.h=14;
        auto item=recipe(material,format,0x514f,depth_format);
        auto program=fixture_model(6);
        item.source.program=program;
        const auto corner=item.source.geometry->vertices;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        mesh->vertices.clear();
        for(unsigned t=0;t<positions.size();++t) {
            for(unsigned i=0;i<3;++i) {
                auto vertex=corner[i];
                vertex.local[0]+=positions[t]-material.x;
                vertex.local[2]=130+(t%4)*20;
                vertex.extra={float(80+8*t),70,25,i==0 ? 32.f : 96.f};
                mesh->vertices.push_back(vertex);
            }
            if(!joined) {
                mesh->count=3;item.source.geometry=mesh;
                queue(item);
                ++item.source.resource;++item.source.instance;
                mesh=std::make_shared<scene_source::WorldGeometry>(*mesh);
                mesh->vertices.clear();
            }
        }
        if(joined) {
            mesh->count=mesh->vertices.size();item.source.geometry=mesh;
            queue(item);
        }
        world_raster_draws=0;
        measure_world=true;
        const auto encoder=encode();
        measure_world=false;
        auto &target=*SC.target().gen;
        return std::pair{read_exact_planes(encoder,target),world_raster_draws};
    };
    for(unsigned format:{PSMCT24,PSMCT32}) for(unsigned depth_format:{PSMZ24,PSMZ16S}) {
        const auto [reference,fragmented_draws]=run(format,false,depth_format);
        const auto prior_covered=covered_field_draws;
        const auto [joined,draws]=run(format,true,depth_format);
        if (g_gpu.covered_field_module && format==PSMCT24 && depth_format==PSMZ16S)
            need(covered_field_draws==prior_covered+1 && draws==1,
                 "joined model FB_ONLY preserves primitive order in one color-input draw");
        need(draws<positions.size()+1 && fragmented_draws==positions.size()*2,
             "disjoint model coverage reduces draws relative to alternating both outcomes per triangle");
        need(same_planes(joined,reference),"disjoint model spans and overlapping tails keep ordered RGBA, R32, and D32");
    }
    if(g_gpu.unlit_coverage_interlock) {
        const auto reference=run(PSMCT24,false,PSMZ16,2);
        const auto before=interlock_coverage_draws;
        const auto joined=run(PSMCT24,true,PSMZ16,2);
        need(interlock_coverage_draws==before+1 && same_planes(reference.first,joined.first),
             "one interlocked mesh preserves overlapping RGB and both depth planes in submission order");
    }
    std::puts("PASS disjoint model coverage keeps ordered RGBA8/R32/D32 and reduces draw calls.");
}

void additive_depth_only_rejection() {
    // At full RGB weight, the forward/reverse blend is byte exact. A rejected
    // texel contributes no RGB but holds back the later tied surface.
    for (const auto blend:{Blend::add,Blend::reverse}) {
        initialize(PSMCT24);
        Layer base;base.z=120;base.color=0x9a628460u;
        Layer mixed;
        mixed.blend=blend;mixed.alpha_test=true;mixed.alpha_fail=2;mixed.compare=3;mixed.z=200;
        mixed.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5432ull;
        mixed.texels={0x80204030u,0x38204030u,0x38206028u,0x80206028u};
        Layer tied;tied.z=200;tied.compare=3;tied.color=0x40e020c0u;
        const std::array layers{base,mixed,tied};
        std::vector<Recipe> recipes;
        for (unsigned i=0;i<layers.size();++i) recipes.push_back(recipe(layers[i],PSMCT24,i+1));
        const auto actual=render(recipes);
        oracle(actual,layers,PSMCT24,"additive/subtractive ZB_ONLY zero-contribution RGB",0);
        std::cout<<"PASS RGB-preserving ZB_ONLY "<<(blend==Blend::add?"additive":"subtractive")
                 <<" ordered RGBA and D32.\n";
    }
}

// Two palettes differ only under fully transparent texels. On a
// bilinear cutout the hidden RGB must not tint the partially covered pixels.
void field_sheet_edges() {
    // Independent layers of one image are ordinary full-UV rectangles,
    // submitted singly. Exercise both axes and their common corner.
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x53484500ull;
    constexpr unsigned depth_format=0x3au;
    initialize(PSMCT24,width,height,depth_format);
    const auto publish_color=[&](unsigned i,unsigned color) {
        std::array<unsigned,256> entries{};
        entries[1]=color;
        gpu::publish_image({{image+i*2+1,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    };
    std::array<Recipe,4> tiles;
    for(unsigned i=0;i<4;++i) {
        const std::array<std::uint8_t,4> indices{1,1,1,1};
        gpu::publish_image({{image+i*2,0,0},2,2,PSMT8,indices});
        publish_color(i,0x80000000u|(i*64u));
        Layer panel;
        panel.color=0x80808080u;panel.blend=Blend::over;
        panel.x=8+24*(i%2);panel.y=4+20*(i/2);panel.w=24;panel.h=20;
        auto &tile=tiles[i];
        tile=recipe(panel,PSMCT24,100+i,depth_format);
        auto &source=tile.source;
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*source.geometry);
        mesh->topology=scene_source::WorldTopology::rectangle;
        mesh->vertices[1]=mesh->vertices[4];mesh->count=2;mesh->vertices.resize(2);
        mesh->vertices[1].uv={2,2};
        source.geometry=mesh;source.space=scene_source::WorldSpace::billboard;
        source.source.kind=scene_source::qmap_rectangle;
        source.resource=scene_source::field_qmap_resource|(100u+i);
        source.atlas_cell=std::array{0,0,1,1};
        source.prim=tile.state.prim=0x156u;
        source.image_source={image+i*2,0,0};
        source.palette_source={{image+i*2+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        auto &context=tile.state.ctx[0];
        context.clamp=5;context.tex1=0x60;
        context.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(1ull<<26)|(1ull<<30)|(1ull<<34);
    }
    const auto draw=[&](unsigned frame,bool reverse=false) {
        for(unsigned i=0;i<4;++i) {
            auto &tile=tiles[reverse ? 3-i : i];
            tile.source.frame=frame;
            queue(tile);
        }
        return read_exact_planes(encode(),*SC.target().gen);
    };
    const auto cold=draw(1);
    // The first panel cannot read a future publication. Its neighbor
    // already sees the first edge, so the step is smaller than stock.
    need((cold.color[12*width+31]&255)==0 && (cold.color[12*width+32]&255)<64,
         "cold joint read ahead or failed to soften its second half");
    auto other=tiles[0];
    other.source.instance+=1000;other.source.anchor[2]+=1;other.source.frame=3;
    queue(other);
    (void)read_exact_planes(encode(),*SC.target().gen);
    const auto aligned=draw(5);
    need(draw(9,true)==aligned,"ordered layer replay depends on draw direction");
    need(cold.depth==aligned.depth && cold.exact==aligned.exact,"panel joins changed depth");
    for(unsigned y=6;y<42;++y)for(unsigned x=10;x<54;++x) {
        const double u=std::clamp((double(x)+.5-32)/12+.5,0.,1.);
        const double v=std::clamp((double(y)+.5-24)/10+.5,0.,1.);
        const int expected=int(std::lround(64*u+128*v));
        need(std::abs(int(aligned.color[y*width+x]&255)-expected)<=1,"full UV sheet has a seam");
    }
    publish_color(1,0x80000000u);
    const auto changed=draw(10),updated=draw(11);
    need((changed.color[12*width+31]&255)==0 && (updated.color[12*width+31]&255)==0,
         "sheet sampled a retired palette");
    tiles[1].source.anchor[2]+=1;
    for(auto &tile:tiles) {
        tile.source.frame=12;
        auto node=queue(tile);
        if(&tile==&tiles[1])
            need(node->material->native_image->palette!=nullptr,"a separate layer acquired a sheet apron");
    }
    const auto separate=read_exact_planes(encode(),*SC.target().gen);
    need((separate.color[32*width+32]&255)>128,"joined row lost its source samples");
    // Terminal panels have a clear suffix. The apron must not replace
    // local AREF values, even when an adjoining tile is fully opaque.
    const std::array<std::uint8_t,4> end{1,1,0,0};
    gpu::publish_image({{image+4,0,0},2,2,PSMT8,end});
    publish_color(2,0x60806040u);
    tiles[0].source.frame=tiles[2].source.frame=13;
    queue(tiles[0]);
    const auto terminal=queue(tiles[2]);
    const auto &padded=*terminal->material->native_image->images[0];
    need(padded.raw_rgba() && padded.width==4 && padded.height==4,"terminal panel was not joined");
    for(unsigned i=0;i<16;++i)
        need((padded.sample(i)>>24)==(i<8 ? 96u : 0u),"neighbor changed panel opacity");
    (void)read_exact_planes(encode(),*SC.target().gen);
    std::puts("PASS field sheet: both axes and corner; alternating layers; palette and alpha isolation");
}

void field_cutout_edges() {
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x45444745ull;
    constexpr unsigned depth_format=0x3au,leaf_color=0x80684828u;
    const auto sample=[&](unsigned padding,bool field,unsigned lower,unsigned upper,bool direct=false) {
        initialize(PSMCT24,width,height,depth_format);
        const std::array<std::uint8_t,4> indices{1,0,2,0};
        std::array<unsigned,256> entries{padding,upper,lower};
        gpu::publish_image({{image,0,0},2,2,PSMT8,indices});
        gpu::publish_image({{image+1,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
        Layer leaf;
        leaf.color=0x80808080u;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=64;
        auto draw=recipe(leaf,PSMCT24,100,depth_format);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
        mesh->topology=scene_source::WorldTopology::strip;
        mesh->vertices[3]=mesh->vertices[4];mesh->count=4;
        for(auto &vertex:mesh->vertices)for(auto &uv:vertex.uv)uv*=2;
        draw.source.geometry=mesh;
        if(field)draw.source.resource=scene_source::field_qmap_resource|100u;
        draw.source.prim=draw.state.prim=0x154u;
        draw.source.image_source={image,0,0};
        draw.source.palette_source={{image+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        auto &context=draw.state.ctx[0];
        context.clamp=5;context.tex1=0x60;
        context.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(1ull<<26)|(1ull<<30)|(1ull<<34);
        if(direct) {
            const std::array<unsigned,4> pixels{upper,padding,lower,padding};
            gpu::publish_image({{image+2,0,0},2,2,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(pixels.data()),sizeof pixels}});
            draw.source.image_source={image+2,0,0};
            draw.source.palette_source={};
            context.tex0&=~(63ull<<20);
        }
        queue(draw);
        return read_exact_planes(encode(),*SC.target().gen);
    };
    const auto reference=sample(leaf_color&0xffffffu,false,leaf_color,leaf_color);
    const auto black=sample(0,true,leaf_color,leaf_color),magenta=sample(0xff00ff,true,leaf_color,leaf_color);
    const auto left=24*width+31,right=left+1;
    need(reference.depth[left]>0 && reference.depth[right]==0 && reference.color[right]!=background,
         "cutout samples straddle AREF and both contribute color");
    need(black==reference && magenta==reference,"hidden RGB tinted a field edge or changed its depth");
    need(sample(0,false,leaf_color,leaf_color)==reference &&
         sample(0xff00ff,false,leaf_color,leaf_color)==reference,
         "hidden RGB tinted an indexed cutout outside field maps");
    need(sample(0,false,leaf_color,leaf_color,true)==reference &&
         sample(0xff00ff,false,leaf_color,leaf_color,true)==reference,
         "direct and paletted alpha edges disagree");
    // A soft edge mixes opaque, partially transparent and clear taps.
    // Using alpha as RGB weight would also distort visible colors, so
    // check a completely nonzero, multi-colour gradient independently.
    constexpr auto soft=0x40684828u;
    const auto extended=sample(leaf_color&0xffffffu,false,soft,leaf_color);
    need(extended.depth!=reference.depth,"partial coverage did not reach the depth gate");
    need(sample(0,true,soft,leaf_color)==extended && sample(0xff00ff,true,soft,leaf_color)==extended,
         "partially transparent field fringe included hidden RGB or changed AREF");
    constexpr auto half_blue=0x40b03020u;
    const auto visible=sample(half_blue,true,soft,leaf_color);
    Layer gradient;gradient.image=image;gradient.linear=true;
    gradient.texels={leaf_color,half_blue,soft,half_blue};
    const auto check=[&](const Pixels &result,unsigned x,unsigned y) {
        const auto texel=shade(gradient,float(x)+.5f,float(y)+.5f);
        const auto expected=compose(background,texel,Blend::over,PSMCT24);
        const auto actual=result.color[y*width+x];
        for(unsigned shift:{0u,8u,16u}) {
            if(std::abs(int((actual>>shift)&255u)-int((expected>>shift)&255u))<=1)continue;
            std::fprintf(stderr,"field gradient at (%u,%u): texel=%08x expected=%08x got=%08x\n",
                         x,y,texel,expected,actual);
            need(false,"visible gradient or signed color reweighted");
        }
    };
    check(visible,31,9);check(visible,32,14);
    constexpr auto bright=0xc0684828u;
    gradient.texels={bright,0,bright,0};
    check(sample(0,true,bright,bright),31,24);
    std::puts("PASS field cutout: black and magenta padding match extended edge RGB, R32 and D32");
}

void atlas_framebuffer_only_coverage() {
    field_cutout_edges();
    field_sheet_edges();
    // The full decoded image mixes alpha. The first, second, and third charts
    // respectively have only accepted samples, only rejected samples, and a
    // rejected neighbor below the V rows. Only the certified cell excludes it.
    // The fourth chart has zero opacity over its complete filter footprint.
    constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x50434d4154ull;
    constexpr auto palette=image+1;
    constexpr unsigned texture_width=32,texture_height=16;
    constexpr unsigned opaque=0x80684828u,fringe=0x20684828u;
    std::array<std::uint8_t,texture_width*texture_height> indices{};
    for (unsigned y=0;y<texture_height;++y) for (unsigned x=0;x<texture_width;++x)
        indices[y*texture_width+x]=x>=24 ? 3u : x<8 || (x>=16 && x<24 && y<8) ? 1u : 2u;
    std::array<unsigned,256> entries{};
    constexpr unsigned depth_format=0x3au; // Z16S, as in the field source.
    for (const bool overbright_elsewhere:{false,true})
    for (const unsigned format:{0x13u,0x1bu}) for (unsigned block=0;block<(overbright_elsewhere ? 2u : 4u);++block) {
        entries[1]=opaque;
        // The extra image cells require signed blending, but neither tested
        // chart can address them. Choose a quarter-opacity RGB contribution
        // with integral bytes so all three planes can compare exactly.
        entries[2]=overbright_elsewhere ? 0x20897761u : fringe;
        entries[3]=overbright_elsewhere ? 0xc0684828u : 0x00684828u;
        initialize(PSMCT24,width,height,depth_format);
        gpu::publish_image({{image,0,0},texture_width,texture_height,format,indices});
        gpu::publish_image({{palette,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});

        Layer leaf;
        leaf.z=200;leaf.color=0x80808080u;leaf.blend=Blend::over;
        leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=96;
        const auto top=0u,bottom=block==2 ? 7u : 15u;
        const auto left=block*8;
        auto draw=recipe(leaf,PSMCT24,1,depth_format);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
        geometry->topology=scene_source::WorldTopology::strip;
        geometry->vertices[3]=geometry->vertices[4];
        geometry->vertices.resize(4);
        geometry->count=4;
        for (auto &vertex:geometry->vertices) {
            vertex.uv[0]=format==0x13u ? left+vertex.uv[0]*8 : left+1+vertex.uv[0]*6;
            vertex.uv[1]=top+vertex.uv[1]*(bottom+1);
        }
        // Retail Qmap meshes keep unused vertex storage after the authored
        // count. Those UVs cannot introduce other atlas cells into the draw.
        geometry->vertices.resize(scene_source::world_vertex_capacity);
        draw.source.geometry=std::move(geometry);
        if (format==0x13u) draw.source.atlas_cell=std::array{int(left),int(top),int(left+7),int(bottom)};
        else draw.source.resource=scene_source::field_qmap_resource|0x0001000000110020ull;
        draw.source.prim|=16u|256u;
        draw.source.image_source={image,0,0};
        draw.source.palette_source={{palette,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        draw.state.prim=draw.source.prim;
        auto &context=draw.state.ctx[0];
        context.clamp=1u|(1u<<2);
        if (format==0x13u) context.clamp=2u|(1u<<2)|(std::uint64_t(left)<<4)|(std::uint64_t(left+7)<<14);
        context.tex0=(1ull<<14)|(std::uint64_t(format)<<20)|(5ull<<26)|(4ull<<30)|(1ull<<34);
        context.tex1=(1u<<5)|(1u<<6);

        if(format==0x1bu && block==3) {
            auto placement=draw;
            auto shape=std::make_shared<scene_source::WorldGeometry>(*draw.source.geometry);
            for(unsigned i=0;i<4;++i)shape->vertices[i].uv={float(i%2)*32.f,float(i/2)*16.f};
            placement.source.geometry=shape;
            placement.source.space=scene_source::WorldSpace::billboard;
            for(unsigned i=0;i<4;++i)placement.source.source.camera.projection[i][i]=1024.f;
            for(unsigned left_edge:{0u,54u}) {
                placement.state.ctx[0].scissor=left_edge|(63ull<<16)|(47ull<<48);
                measure_world=true;
                const auto before_crop=world_raster_draws;
                const auto cropped=render({placement});
                const auto issued=world_raster_draws-before_crop;
                measure_world=false;
                auto uncropped=placement;
                uncropped.source.resource=0x3311;uncropped.source.instance=0x3311;
                measure_world=true;
                const auto before_full=world_raster_draws;
                const auto full=render({uncropped});
                const auto reference_calls=world_raster_draws-before_full;
                measure_world=false;
                need(cropped.color==full.color && cropped.depth==full.depth,"Qmap support matches original sampler");
                if(left_edge)need(!issued && std::ranges::all_of(full.color,[](auto c){return c==background;}) &&
                    std::ranges::all_of(full.depth,[](auto z){return z==0.f;}),"visible Qmap margin must be inert");
                else need(issued && std::ranges::any_of(full.depth,[](auto z){return z>0.f;}),"visible Qmap interior");
                std::cout<<"QMAP_SUPPORT left="<<left_edge<<" draws="<<issued<<" reference="<<reference_calls<<'\n';
            }
        }
        const auto before=world_raster_draws,pc_before=pc_material_draws,copies_before=world_color_copies;
        measure_world=pc_track_materials=true;
        queue(draw);
        const auto actual=read_exact_planes(encode(),*SC.target().gen);
        measure_world=pc_track_materials=false;
        const auto draws=world_raster_draws-before;
        if(overbright_elsewhere)
            need(pc_material_draws>pc_before && world_color_copies==copies_before,
                 "bounded atlas cell uses attachment blending without a destination snapshot");

        // Feed the same sampler and texels through a source without the Qmap
        // coverage proof. That route keeps both outcomes for exact comparison.
        const auto qualified=draw;
        if(draw.source.atlas_cell) {
            // Independent reference: explicitly set both GS region-clamp axes.
            context.clamp=10u|(std::uint64_t(left)<<4)|(std::uint64_t(left+7)<<14)|
                (std::uint64_t(top)<<24)|(std::uint64_t(bottom)<<34);
        }
        draw.source.resource=1001;draw.source.instance=1001;draw.source.atlas_cell.reset();
        const auto before_reference=world_raster_draws,reference_copies=world_color_copies;
        drew_field_full_feedback=false;
        measure_world=true;
        queue(draw);
        const auto baseline=read_exact_planes(encode(),*SC.target().gen);
        measure_world=false;
        const auto reference_draws=world_raster_draws-before_reference;
        if(overbright_elsewhere)
            need(world_color_copies>reference_copies || drew_field_full_feedback,
                 "unqualified atlas reference keeps signed destination feedback");
        if(block==3)need(!draws,"fully transparent atlas cell issued raster work");
        need(actual==baseline,"atlas metadata must not change RGBA8, R32 or D32");
        if(overbright_elsewhere && format==0x1bu && !block) {
            auto moved=qualified;
            // Reuse the same source owner so a retained opacity proof must
            // be invalidated by publication of the changed UV transform.
            moved.source.frame=2;
            moved.source.uv_transform[2]=24.f;
            const auto copies=world_color_copies;
            drew_field_full_feedback=false;
            measure_world=true;
            queue(moved);
            const auto changed=read_exact_planes(encode(),*SC.target().gen);
            measure_world=false;
            need(world_color_copies>copies || drew_field_full_feedback,
                 "moving the UV chart revokes its bounded attachment material");
            moved.source.resource=1003;moved.source.instance=1003;moved.source.atlas_cell.reset();
            queue(moved);
            const auto unqualified=read_exact_planes(encode(),*SC.target().gen);
            need(changed==unqualified && changed.color!=actual.color,
                 "moved UVs retain signed overbright blending and exact depth");
        }
        if (block!=2 || format==0x13u) {
            // The entire certified third cell is opaque, including the last row.
            leaf.color=entries[block==0 || block==2 ? 1 : block==1 ? 2 : 3];
            oracle(actual,std::span(&leaf,1),PSMCT24,"sealed atlas FB_ONLY retains exact color and depth",0);
        } else {
            const auto upper=5*width+10,lower=43*width+10;
            need(actual.color[upper]==compose(background,opaque,Blend::over,PSMCT24) &&
                 actual.depth[upper]==200*depth_unit,"atlas bright interior writes exact color and depth");
            // Unbounded v=7.9; the neighboring row has alpha 32. The original filter
            // rounds 128*.6+32*.4 to 90, which fails the authored alpha test.
            const auto edge=(90u<<24)|(fringe&0xffffffu);
            const auto expected=compose(background,edge,Blend::over,PSMCT24);
            const auto channels=std::array{0u,8u,16u};
            need(actual.depth[lower]==0.f && (actual.color[lower]>>24)==(background>>24) &&
                 std::all_of(channels.begin(),channels.end(),[&](unsigned shift) {
                     const auto a=int((actual.color[lower]>>shift)&255u),b=int((expected>>shift)&255u);
                     return std::abs(a-b)<=1;
                 }),"outside bilinear atlas row still affects the original RGB and depth gate");
        }
        std::cout<<"PASS atlas FB_ONLY format="<<format<<" block="<<block<<" unrelated_overbright="<<overbright_elsewhere
                 <<" exact RGBA and depth, draws="<<draws
                 <<" reference_draws="<<reference_draws<<'\n';
    }
}

void precomposed_field_planes() {
    // Use production World admission and both recorders, not a second
    // implementation of vertex projection. Compare every attachment with
    // the same renderer's GPU-composed chart, including a camera change.
    enum class Route { world_object, billboard_object, identity, translation, billboard, camera_axes };
    const bool supports_indirect=g_gpu.world_indirect;
    unsigned resource=0x465043;
    for(bool indirect:{false,true}) {
        if(indirect && !supports_indirect)continue;
        g_gpu.world_indirect=indirect;
        for(auto route:{Route::world_object,Route::billboard_object,Route::identity,
                       Route::translation,Route::billboard,Route::camera_axes}) {
            const bool object_chart=route==Route::world_object || route==Route::billboard_object;
            const bool billboard=route==Route::billboard_object || route==Route::billboard || route==Route::camera_axes;
            initialize(PSMCT24,width,height,PSMZ16);
            Layer layer;
            layer.x=5;layer.y=5;layer.w=18;layer.h=12;layer.z=180;layer.dx=17;
            layer.image=at1_tim2_transfer::kNativeSourceBit|0x4649454c44ull;
            layer.texels={0x804868a0u,0x80684820u,0x80503890u,0x80906840u};
            auto item=recipe(layer,PSMCT24,++resource,PSMZ16);
            if(object_chart) {
                auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
                mesh->count=12;
                for(unsigned i=0;i<6;++i) {
                    mesh->vertices[i+6]=mesh->vertices[i];
                    auto &v=mesh->vertices[i+6];
                    v.local[0]+=22.f;v.local[1]+=12.f;v.local[2]+=31.f;
                }
                item.source.geometry=mesh;
                item.source.model[0][1]=.125f;
                item.source.billboard[0][0]=1.125f;item.source.billboard[1][0]=.0625f;
            }
            if(route!=Route::identity)item.source.model[3][0]=2.f;
            item.source.space=billboard ? scene_source::WorldSpace::billboard : scene_source::WorldSpace::world;
            item.source.source.kind=scene_source::actor_strip;
            item.source.anchor={3,2,0,1};
            auto &camera=item.source.source.camera;
            camera.view[0][1]=.0625f;camera.view[3][0]=1.5f;
            camera.projection[0][1]=.125f;camera.projection[3][1]=1.f;
            if(route==Route::camera_axes) {
                camera.axes={scene_source::Vector{0,1,0,0},scene_source::Vector{-1,0,0,0},
                             scene_source::Vector{0,0,1,0}};
                item.source.billboard=camera.axes;
                item.source.anchor[0]=24.f;
            }
            const auto node=queue(item);
            need(node->mesh->count==(object_chart ? 12u : 6u),"fixture admits the requested Field mesh");
            const auto authored=read_exact_planes(encode(),*SC.target().gen);
            auto &target=*SC.target().gen;
            const auto &source=node->source.object;
            const auto paint=[&](bool precompose,bool physical,const scene_source::WorldPose &pose,
                                 const scene_source::Camera &sample_camera,bool check_held,bool admitted) {
                const auto encoder=at1VkBeginEncoding(g_device);
                clear(encoder,target);
                SceneRenderPass pass;
                SceneBindings bindings;
                VisualWorldUploads uploads(g_device,encoder,0);
                uploads.precompose_field=object_chart && precompose;
                uploads.precompose_camera=!object_chart && precompose;
                const SampledWorld sample(source,pose,sample_camera);
                need(record_world_instance(encoder,pass,bindings,*node,sample,target,
                    target.color,target.depth,false,node->program_state(),uploads,nullptr,false,nullptr,physical),
                    "record Field chart fixture");
                need(pass.finish() && uploads.finish(),"seal Field chart fixture");
                if(check_held) {
                    const auto &preparation=node->preparation(physical);
                    need(preparation.uploaded_chart.has_value()==(object_chart && admitted),
                         "held Field pose selected the expected packed or raw uniform");
                    if(!object_chart) {
                        const auto *lease=world_camera_parameters(sample_camera,preparation.state,precompose);
                        const auto flag=billboard ? camera_billboard_chart_bit : camera_world_chart_bit;
                        need(lease && bool(lease->chart_flags&flag)==admitted,
                             "camera chart has the expected binary32 proof");
                        if(admitted) {
                            const auto kind=unsigned(preparation.state.xy_kind[2]);
                            need(bool(kind&world_model_identity_bit)==(route==Route::identity) &&
                                 bool(kind&world_model_axes_bit)==!billboard &&
                                 bool(kind&world_billboard_axes_bit)==(route==Route::billboard) &&
                                 bool(lease->chart_flags&camera_alternate_axes_bit)==(route==Route::camera_axes),
                                 "local chart and camera basis select the correct shared projection");
                            // Different anchors/translations do not own another
                            // camera upload when their axes and camera agree.
                            auto shifted=preparation.state;
                            shifted.model[3][0]+=1.f;shifted.billboard[3][0]+=1.f;
                            const auto *shared=world_camera_parameters(sample_camera,shifted,true);
                            need(shared==lease,"distinct objects share the camera chart lease");
                        }
                    }
                }
                return read_exact_planes(encoder,target);
            };
            for(bool physical:{false,true}) {
                const auto raw=paint(false,physical,source,camera,true,false);
                need(same_planes(raw,authored) && std::ranges::any_of(raw.exact,[](auto z){return z!=0;}) &&
                     std::ranges::any_of(raw.color,[](auto c){return c!=background;}),
                     "Field fixture covers color and both depth planes");
                const auto resident=node->preparation(physical).uniform.slice;
                const auto stable_pose=[&] {
                    if(object_chart)return;
                    const auto &now=node->preparation(physical).uniform.slice;
                    need(now.buffer==resident.buffer && now.offset==resident.offset,
                         "camera-only update retains the object's existing pose slice");
                };
                need(same_planes(raw,paint(true,physical,source,camera,true,true)),
                     "precomposed Field chart preserves RGBA8/R32/D32");
                stable_pose();
                auto changed=camera;
                changed.view[3][0]+=3.f;changed.projection[3][1]+=.75f;
                const auto moved=paint(false,physical,source,changed,true,false);
                need(moved.color!=raw.color &&
                     same_planes(moved,paint(true,physical,source,changed,true,true)),
                     "held Field pose follows the new camera, including prepared recording");
                stable_pose();
                auto pose=static_cast<const scene_source::WorldPose &>(source);
                if(route==Route::camera_axes)pose.anchor[0]+=2.25f;
                else pose.model[3][0]+=2.25f;
                const auto dynamic=paint(false,physical,pose,changed,false,false);
                need(dynamic.color!=moved.color &&
                     same_planes(dynamic,paint(true,physical,pose,changed,false,true)),
                     "dynamic Field pose retains the sampled chart and both depth views");
                if(route==Route::camera_axes) {
                    // A different camera basis must not be borrowed by the
                    // same held object. Its old axes remain authoritative.
                    auto other=changed;
                    other.axes=camera.axes;
                    other.axes[0]={1,0,0,0};other.axes[1]={0,1,0,0};
                    const auto baseline=paint(false,physical,source,other,false,false);
                    need(same_planes(baseline,paint(true,physical,source,other,false,false)),
                         "unmatched billboard axes retain the original GPU chart");
                }
                changed.projection[0][2]=std::numeric_limits<float>::denorm_min();
                const auto uncertain=paint(false,physical,source,changed,true,false);
                need(same_planes(uncertain,paint(true,physical,source,changed,true,false)),
                     "uncertain matrix returns to the original GPU chart");
                stable_pose();
            }
        }
    }
    g_gpu.world_indirect=supports_indirect;
    std::puts("PASS precomposed Field: object and shared camera charts, direct and indirect, source and visual, moving camera/pose and uncertain-matrix fallback preserve RGBA8/R32/D32.");
}

void clipped_direct_field_coverage() {
    initialize(PSMCT24);
    Layer edge;
    edge.x=width-4;edge.w=16;edge.z=200;
    edge.blend=Blend::over;edge.alpha_test=true;edge.alpha_fail=1;edge.reference=96;
    edge.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5355ull;
    edge.texels={0x80684828u,0x80684828u,0x20806448u,0x20806448u};
    auto outside=edge;
    outside.x=width+20;
    auto visible=recipe(edge,PSMCT24,1);
    const auto hidden=recipe(outside,PSMCT24,2);
    const auto reference=render({visible});
    const auto actual=render({visible,hidden});

    oracle(actual,std::span(&edge,1),PSMCT24,"clipped mixed direct field RGB and depth");
    need(actual.color==reference.color && actual.depth==reference.depth,
         "off-scissor mixed coverage leaves both attachments unchanged");
    std::puts("PASS direct off-scissor mixed coverage leaves the attachments unchanged and retains the clipped edge.");
}

void hip_snapshot_bounds() {
    // Qualify the snapshot route even on devices supporting ordered feedback.
    const auto interlock=std::exchange(g_gpu.map_ordered_pipeline,nullptr);
    const auto unlit=std::exchange(g_gpu.unlit_ordered_pipeline,nullptr);
    struct RestoreOrdered {
        At1VkRenderPipeline saved,unlit;
        ~RestoreOrdered() { g_gpu.map_ordered_pipeline=saved;g_gpu.unlit_ordered_pipeline=unlit; }
    } restore{interlock,unlit};
    constexpr unsigned depth_format=0x3au;
    initialize(PSMCT24,width,height,depth_format);
    Layer leaf;
    leaf.x=8;leaf.y=7;leaf.w=27;leaf.h=25;leaf.z=200;
    leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=64;
    leaf.blend=Blend::over;leaf.image=at1_tim2_transfer::kNativeSourceBit|0x484950434full;
    leaf.texels={0xc0644868,0x20403018,0xc0644868,0x20403018};
    auto model=recipe(leaf,PSMCT24,100,depth_format);
    auto geometry=std::make_shared<scene_source::WorldGeometry>(*model.source.geometry);
    for (auto &vertex:geometry->vertices) vertex.extra={128,128,128,128};
    model.source.geometry=geometry;
    auto program=std::make_shared<scene_source::WorldModelState>();
    program->program=7; // ordinary projection, clip test and no winding rejection
    program->camera=program->normal=identity;program->clip={0,0,0,1000};
    model.source.program=program;
    Layer layer=leaf;
    layer.image=0;layer.alpha_test=false;layer.blend=Blend::replace;layer.z=100;layer.color=0x80587a90;
    auto backdrop=recipe(layer,PSMCT24,1,depth_format);
    auto occluder=layer;
    occluder.x=16;occluder.w=6;occluder.z=250;occluder.color=0x80104090;
    auto ahead=recipe(occluder,PSMCT24,2,depth_format);
    const auto render_model=[&](Recipe input) {
        if (!(input.source.resource>>63)) {
            // Equivalent model coordinates outside the bounded CPU projection.
            // Power-of-two rescaling keeps the GPU clip positions exactly equal.
            auto reference=std::make_shared<scene_source::WorldGeometry>(*input.source.geometry);
            for (auto &v:reference->vertices) v.local[0]*=0x1p25f;
            for (auto &v:input.source.model[0]) v*=0x1p-25f;
            input.source.geometry=std::move(reference);
        }
        return render({backdrop,ahead,input});
    };
    const auto baseline=render_model(model);
    const auto without_model=render({backdrop,ahead});
    const auto accepted=12*width+12,rejected=12*width+29,occluded=12*width+18;
    need(baseline.depth[accepted]==200*depth_unit && baseline.depth[rejected]==100*depth_unit &&
         baseline.depth[occluded]==250*depth_unit && baseline.color[accepted]!=without_model.color[accepted] &&
         baseline.color[rejected]!=without_model.color[rejected] && baseline.color[occluded]==without_model.color[occluded],
         "fixture exercises overbright RGB, conditional depth and a nearer occluder");
    auto hip=model;
    hip.source.instance=101;hip.source.resource=(1ull<<63)|101;
    const auto candidate=render_model(hip);
    need(same_color_depth(candidate,baseline),"HiP snapshot ROI retains exact RGBA8 and D32 at overlap and alpha edges");
    for (auto space:{scene_source::WorldSpace::world,scene_source::WorldSpace::billboard}) {
        auto field=recipe(leaf,PSMCT24,118,depth_format);
        field.source.space=space;
        field.source.source.camera.view[3][0]=2.f;
        field.source.source.camera.projection[3][1]=1.f;
        if (space==scene_source::WorldSpace::billboard) field.source.anchor[0]=3.f;
        const auto bytes=world_color_copy_bytes;
        measure_world=true;
        const auto expected=render_model(field);
        const auto split_bytes=world_color_copy_bytes-bytes;
        field.source.resource|=1ull<<63;
        const auto actual=render_model(field);
        const auto shared_bytes=world_color_copy_bytes-bytes-split_bytes;
        measure_world=false;
        need(same_color_depth(expected,actual) && actual.color!=without_model.color,
             "field triangles preserve overlapping blended colors and exact Z on the moving camera chart");
        std::cout<<"Field framebuffer bytes, space="<<unsigned(space)
                 <<" unrestricted="<<split_bytes<<" projected="<<shared_bytes<<'\n';
    }
    // Identical screen coverage is not a shared-edge separation proof:
    // the second translucent primitive must see the first primitive's RGB/Z.
    auto overlap_model=model,overlap_hip=hip;
    auto overlap_geometry=std::make_shared<scene_source::WorldGeometry>(*geometry);
    for (unsigned i=0;i<3;++i) overlap_geometry->vertices[i+3]=overlap_geometry->vertices[i];
    overlap_model.source.geometry=overlap_hip.source.geometry=overlap_geometry;
    overlap_model.source.instance=overlap_model.source.resource=102;
    overlap_hip.source.instance=103;overlap_hip.source.resource=(1ull<<63)|103;
    const auto overlap_baseline=render_model(overlap_model);
    const auto overlap_candidate=render_model(overlap_hip);
    need(same_color_depth(overlap_candidate,overlap_baseline),
        "overlapping triangles preserve ordered color and depth");

    // The packed strip expands to the same two triangles; its shared source
    // indices also exercise the rolling projection cache.
    auto strip_model=model,strip_hip=hip;
    auto strip_geometry=std::make_shared<scene_source::WorldGeometry>(*geometry);
    strip_geometry->topology=scene_source::WorldTopology::strip;
    strip_geometry->vertices[3]=strip_geometry->vertices[4];
    strip_geometry->count=4;
    strip_model.source.geometry=strip_hip.source.geometry=strip_geometry;
    strip_model.source.instance=strip_model.source.resource=104;
    strip_hip.source.instance=105;strip_hip.source.resource=(1ull<<63)|105;
    const auto strip_baseline=render_model(strip_model);
    const auto strip_candidate=render_model(strip_hip);
    need(same_color_depth(strip_candidate,strip_baseline),
        "strip preserves color and depth at shared edges");

    auto winding=std::make_shared<scene_source::WorldModelState>(*program);
    winding->program=6;
    model.source.program=hip.source.program=winding;
    const auto winding_baseline=render_model(model);
    const auto winding_candidate=render_model(hip);
    need(same_color_depth(winding_candidate,winding_baseline),
        "HiP winding preserves exact overlap");
    auto back_faces=std::make_shared<scene_source::WorldGeometry>(*geometry);
    for (unsigned at=0;at<back_faces->count;at+=3)
        std::swap(back_faces->vertices[at+1],back_faces->vertices[at+2]);
    auto back_model=model,back_hip=hip;
    back_model.source.geometry=back_hip.source.geometry=back_faces;
    back_model.source.resource=back_model.source.instance=106;
    back_hip.source.resource=(1ull<<63)|107;back_hip.source.instance=107;
    need(same_color_depth(render_model(back_model),without_model) && same_color_depth(render_model(back_hip),without_model),
        "back-facing model triangles preserve both attachments");
    auto strip_winding=std::make_shared<scene_source::WorldModelState>(*winding);
    strip_winding->program=1;
    strip_model.source.program=strip_hip.source.program=strip_winding;
    const auto strip_winding_reference=render_model(strip_model);
    need(same_color_depth(render_model(strip_hip),strip_winding_reference) &&
         strip_winding_reference.depth[accepted]==200*depth_unit,
        "lit triangle strip honors alternating winding and still reaches the attachment");
    auto edge=std::make_shared<scene_source::WorldModelState>(*program);
    edge->clip={1,0,0,2040}; // the left vertices sit on the model clip threshold
    model.source.program=hip.source.program=edge;
    const auto edge_baseline=render_model(model);
    const auto edge_candidate=render_model(hip);
    need(same_color_depth(edge_candidate,edge_baseline),
        "a model at the clip threshold preserves exact color and depth");

    // A projective pole leaves some source corners behind the camera.
    auto pole=std::make_shared<scene_source::WorldModelState>(*program);
    pole->camera[0][3]=.1f;
    pole->camera[3][3]=-1.f;
    model.source.program=hip.source.program=pole;
    const auto pole_baseline=render_model(model);
    const auto pole_candidate=render_model(hip);
    need(same_color_depth(pole_candidate,pole_baseline),
        "geometry crossing clip W preserves exact color and depth");
    std::puts("PASS HiP shared edges, ordered overlap, strips, winding and clipping preserve exact RGBA8 and D32.");
}

void qmap_raster_depth_case(unsigned format,unsigned physical_w,unsigned physical_h,bool check_local=false) {
    const auto depth_format=check_local ? 0x32u : 0x31u;
    initialize(format,physical_w,physical_h,depth_format);
    const unsigned z=check_local ? 0xabceu : 0x9abcdeu;
    constexpr unsigned opaque=0x80684828u,fringe=0x20684828u;
    Layer leaf;
    leaf.z=z;leaf.blend=Blend::over;
    leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=96;
    leaf.image=at1_tim2_transfer::kNativeSourceBit|0x514d415044ull;
    leaf.texels={opaque,fringe,opaque,0x00684828u};
    auto sprite=recipe(leaf,format,100,depth_format);
    auto mesh=std::make_shared<scene_source::WorldGeometry>(*sprite.source.geometry);
    mesh->topology=scene_source::WorldTopology::rectangle;
    mesh->vertices[1]=mesh->vertices[4];
    mesh->vertices[0].local[2]=z-9;
    mesh->vertices[1].uv={2,2};
    mesh->vertices.resize(2);
    mesh->count=2;
    sprite.source.geometry=mesh;
    sprite.source.space=scene_source::WorldSpace::billboard;
    sprite.source.source.kind=scene_source::qmap_rectangle;
    sprite.source.prim=(sprite.source.prim&~7u)|6u|256u;
    sprite.state.prim=sprite.source.prim;

    Layer base=leaf; base.image=0;base.alpha_test=false;base.blend=Blend::replace;
    base.z=z-1;base.color=0x80322117u;
    Layer blocker=base;blocker.x=28;blocker.w=8;blocker.z=z+(check_local ? 128 : 1);blocker.color=0x80123964u;
    auto behind=recipe(base,format,1,depth_format),ahead=recipe(blocker,format,2,depth_format);
    std::shared_ptr<const WorldInstance> sampled_sprite;
    const auto draw=[&](const Recipe *item) {
        queue(behind);queue(ahead);
        if (item) {
            gpu::draw_world_geometry(item->state,item->source);
            if (check_local) {
                sampled_sprite=live::LV.ops.back().world;
                const auto &material=*sampled_sprite->material;
                need(material.native_image && can_use_stock_level_zero(material),
                     "stock texture in ordered Qmap coverage uses the level-zero program");
                live::WorldMaterial probe;probe.native_image=material.native_image;
                probe.setup=material.setup;probe.setup[36]=1;
                need(!can_use_stock_level_zero(probe),"mipped images keep the general sampler");
                probe.setup[36]=0;
                for (unsigned flag:{8u,16u,4096u,4194304u}) {
                    probe.setup[25]=flag;
                    need(!can_use_stock_level_zero(probe),"framebuffer sources keep their native address chart");
                }
                probe.setup[0]|=16384u;probe.setup[25]=1048576u;probe.setup[14]=PSMCT32;
                need(!can_use_stock_level_zero(probe),"direct-color anisotropic footprints keep all samples");
                probe.setup[14]=PSMT8;
                need(can_use_stock_level_zero(probe),"indexed textures retain their authored bilinear taps");
            }
        }
        const auto encoder=encode();
        if(check_local)SC.target().gen->depth_owner->ensure_integer(encoder,physical_w,physical_h,SC.target().gen->depth);
        return read(encoder,SC.target().gen->color,SC.target().gen->depth,physical_w,physical_h,
                    check_local ? SC.target().gen->depth_owner->integer : nullptr);
    };
    const auto local_passes=covered_field_passes;
    const auto baseline=draw(&sprite);
    const auto at=[&](unsigned x,unsigned y) {
        return y*physical_h/height*physical_w+x*physical_w/width;
    };
    const auto pass=at(20,12),fail=at(44,12),blocked=at(31,12);
    need(baseline.depth[pass]==z*depth_unit && baseline.depth[fail]==(z-1)*depth_unit &&
         baseline.depth[blocked]==blocker.z*depth_unit,"fixture exercises second-corner Z, FB_ONLY and occlusion");
    const auto without_sprite=draw(nullptr);
    need(baseline.color[pass]!=without_sprite.color[pass] &&
         baseline.color[fail]!=without_sprite.color[fail] &&
         baseline.color[blocked]==without_sprite.color[blocked],
         "fixture exercises both color outcomes and an occluded overlap");

    if(check_local) {
        auto module=std::exchange(g_gpu.covered_field_module,nullptr);
        if(module)need(covered_field_passes>local_passes,"overlapping FB_ONLY material used ordered integer depth");
        const auto control=draw(&sprite);
        g_gpu.covered_field_module=module;
        need(same_planes(baseline,control),
             "one Qmap raster preserves all color, R32, and D32 samples against both coverage passes");
        if (module) {
            OwnedScene scene;
            scene.device=g_device;scene.continuity=1;scene.projection=1.f;
            scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
            scene.clear={13,29,47,199};scene.actions.emplace_back(OwnedScene::World{sampled_sprite});
            const auto image=make_gen(width,height,width,height);
            const auto window=::at1::vulkan_scene::VisualTarget::retain({1,width,height},image->id,image->color,image->depth,0xffffffu);
            const auto replay=[&] {
                const auto encoder=at1VkBeginEncoding(g_device);
                need(scene.record(1,encoder,*window,image.get()),"record first World after clear");
                return read_exact_planes(encoder,*image);
            };
            const auto clears=covered_clear_passes,passes=covered_field_passes;
            const auto fused=replay();
            need(covered_clear_passes==clears+1 && covered_field_passes==passes+1,
                "one Qmap pass owns both initialization and the first coverage raster");
            g_gpu.covered_field_module=nullptr;
            const auto separate=replay();
            g_gpu.covered_field_module=module;
            need(same_planes(fused,separate) && fused.color.front()==0xc72f1d0du,
                "first Qmap preserves authored RGBA and both Z planes including empty background");
            // A partial Screen writer leaves the clear visible and exercises
            // the ordinary fixed-function D32 path before the field material.
            const auto after_screen=[&](unsigned origin,bool ordered) {
                OwnedScene layered;
                layered.device=g_device;layered.continuity=1;layered.projection=1.f;
                layered.width=layered.logical_w=width;layered.height=layered.logical_h=height;
                layered.clear=scene.clear;
                OwnedScene::RasterSetup setup{};
                setup[0]=512u|2048u;setup[3]=PSMCT24;setup[6]=PSMZ16S;
                setup[7]=1u<<8;setup[23]=0xffffu;setup[32]=origin;
                OwnedScene::Draw tile{};
                tile.run.look.zwrite=true;tile.run.look.mask=7;
                tile.run.shapes=1;tile.run.vertices=6;
                tile.run.scissor[2]=width;tile.run.scissor[3]=height;
                const auto vertex=[&](float x,float y) {
                    return Vtx{x,y,float(origin)*depth_unit,90,110,130,128,0,0,1,0,0};
                };
                const std::array corners{vertex(0,0),vertex(52,0),vertex(0,40),
                                         vertex(52,0),vertex(52,40),vertex(0,40)};
                layered.hold_draw(tile,setup.data(),corners);
                layered.actions.emplace_back(OwnedScene::World{sampled_sprite});
                if (!ordered)g_gpu.covered_field_module=nullptr;
                const auto encoder=at1VkBeginEncoding(g_device);
                need(layered.record(1,encoder,*window,image.get()),"record fixed Screen before Qmap");
                auto result=read_exact_planes(encoder,*image);
                g_gpu.covered_field_module=module;
                return result;
            };
            for (const unsigned origin:{0u,91u}) {
                const auto checked=after_screen(origin,true),split=after_screen(origin,false);
                need(same_planes(checked,split) &&
                     checked.exact.front()==origin && checked.depth.front()==origin*depth_unit,
                     "Screen followed by Qmap preserves RGBA, raw Z and all D32 bits");
            }
            auto outside=std::make_shared<WorldInstance>(*sampled_sprite);
            outside->scissor={physical_w,0,0,physical_h};
            scene.actions[0]=OwnedScene::World{outside};
            scene.geometry_current=false;
            const auto draws=world_raster_draws,empty_clears=covered_clear_passes;
            measure_world=true;
            const auto empty=replay();
            measure_world=false;
            need(covered_clear_passes==empty_clears+1,"culled first Qmap retains a full attachment clear");
            need(world_raster_draws==draws,"first Qmap outside the viewport issues no raster");
            need(std::ranges::all_of(empty.color,[](auto c){return c==0xc72f1d0du;}) &&
                std::ranges::all_of(empty.depth,[](auto d){return d==0.f;}) &&
                std::ranges::all_of(empty.exact,[](auto z){return !z;}),
                "a culled first Qmap still clears the whole previously occupied color and both depth planes");
        }
        // RGB of a transparent texel still contributes with nonzero FIX.
        // The same zero-alpha sample leaves all three planes alone when its
        // own alpha controls the blend.
        auto fixed=sprite;
        fixed.state.ctx[0].alpha=0x64u|(64ull<<32); // (Cs-Cd)*FIX/128+Cd
        const auto fixed_result=draw(&fixed);
        g_gpu.covered_field_module=nullptr;
        const auto fixed_reference=draw(&fixed);
        g_gpu.covered_field_module=module;
        const auto clear_texel=at(44,36);
        need(same_planes(fixed_result,fixed_reference) &&
             fixed_result.color[clear_texel]!=without_sprite.color[clear_texel] &&
             baseline.color[clear_texel]==without_sprite.color[clear_texel] &&
             baseline.exact[clear_texel]==fixed_result.exact[clear_texel],
             "a rejected transparent texel preserves Z and follows its actual RGB blend weight");
        // Asymmetric four-channel texels expose gather component or tap
        // swaps. The interior includes transparent RGB, alpha fringes and
        // coverage on both sides of AREF, up to the authored clamp edges.
        constexpr auto indexed=at1_tim2_transfer::kNativeSourceBit|0x514d494e4bull;
        std::array<std::uint8_t,32> indices{};
        for (unsigned y=0;y<4;++y) for (unsigned x=0;x<8;++x)
            indices[8*y+x]=x<3 ? 0u : 1u+(x+3*y)%4u;
        std::array<unsigned,256> palette{};
        palette[0]=0x00dae8b5u;palette[1]=0x7f104166u;palette[2]=0x6037cb04u;
        palette[3]=0x5f8c361eu;palette[4]=0x279764b8u;
        gpu::publish_image({{indexed,0,0},8,4,PSMT8,indices});
        gpu::publish_image({{indexed+1,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        auto filtered=sprite;
        auto rectangle=std::make_shared<scene_source::WorldGeometry>(*mesh);
        rectangle->vertices[1].uv={8,4};
        filtered.source.geometry=rectangle;filtered.source.instance+=100;
        filtered.source.image_source={indexed,0,0};
        filtered.source.palette_source={{indexed+1,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
        auto &raster=filtered.state.ctx[0];
        raster.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(3ull<<26)|(2ull<<30)|(1ull<<34);
        raster.tex1=(1u<<5)|(1u<<6);
        for (const auto clamp:{5ull,10ull|(1ull<<4)|(6ull<<14)|(1ull<<24)|(2ull<<34)}) {
            raster.clamp=clamp;
            const auto before=covered_field_passes;
            const auto sampled=draw(&filtered);
            need(!module || covered_field_passes>before,"mixed indexed bilinear Qmap uses ordered coverage");
            g_gpu.covered_field_module=nullptr;
            const auto ordinary=draw(&filtered);
            g_gpu.covered_field_module=module;
            need(same_planes(sampled,ordinary) &&
                 sampled.color!=without_sprite.color && sampled.exact!=without_sprite.exact,
                 "transparent, fractional and accepted Qmap texels preserve all three attachments");
        }
        // A decoded field cutout, its actor and a DECAL all have the same
        // coverage and blend state. Changing the sampler or texture function
        // must not reuse the previous draw's interpretation of transparent RGB.
        for (auto &color:std::span(palette).subspan(1,4)) color=(color&0xffffffu)|0x80000000u;
        gpu::publish_image({{indexed+2,0,0},256,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
        auto foliage=filtered;
        foliage.source.palette_source.image={indexed+2,0,0};
        foliage.source.resource=scene_source::field_qmap_resource|102u;
        foliage.source.instance+=2;
        foliage.state.ctx[0].clamp=5;
        auto tinted=std::make_shared<scene_source::WorldGeometry>(*rectangle);
        for (auto &vertex:tinted->vertices) vertex.rgba=0x80503874u;
        foliage.source.geometry=tinted;
        auto actor=foliage;
        actor.source.source.kind=scene_source::actor_sprite;
        actor.source.resource=103;actor.source.instance++;
        auto decal=foliage;
        decal.state.ctx[0].tex0|=1ull<<35;
        const auto verify=[&](const Recipe &item) {
            const auto candidate=draw(&item);
            g_gpu.covered_field_module=nullptr;
            const auto control=draw(&item);
            g_gpu.covered_field_module=module;
            need(same_planes(candidate,control),"fixed UV coverage matches independent color, R32 and D32");
            return candidate;
        };
        const auto padded=verify(foliage),body=verify(actor),decaled=verify(decal);
        need(padded.color!=body.color && padded.color!=decaled.color && same_planes(verify(foliage),padded),
             "actor filtering, transparent field padding and texture functions remain distinct after reuse");
        // Equal depths blend for GEQUAL, and are discarded for GREATER.
        base.z=z;
        behind=recipe(base,format,1,depth_format);
        const auto equal=draw(&sprite);
        auto strict=sprite;
        strict.state.ctx[0].test|=1u<<17;
        const auto rejected=draw(&strict);
        g_gpu.covered_field_module=nullptr;
        const auto equal_control=draw(&sprite);
        const auto strict_control=draw(&strict);
        g_gpu.covered_field_module=module;
        need(same_planes(equal,equal_control) &&
             same_planes(rejected,strict_control) &&
             equal.color[pass]!=rejected.color[pass],"ordered Qmap depth equality and strict rejection");

        // A retained fractional D32 must distinguish incoming native Z from
        // the rounded integer even after both opacity gates have drawn.
        if (module) {
            const auto fractional=[&] {
                initialize_fixture_target(sprite.state);
                seed_fixture_planes([&](unsigned x,unsigned) {
                    const float prior=float(z)+(x>=width/4 ? -.5f : .5f);
                    return PlaneSeed{background,unsigned(prior),prior};
                });
                publish(leaf);
                for(unsigned i=0;i<2;++i) {
                    ++sprite.source.instance;
                    gpu::draw_world_geometry(sprite.state,sprite.source);
                }
                const auto encoder=encode(false);
                scene_export_depth(encoder,fixture_color);
                const auto surface=scene_read_surface(fixture_color);
                return read(encoder,surface.color.color,surface.depth,width,height,surface.integer);
            };
            const auto start=covered_field_passes,draw_start=covered_field_draws;
            const auto folded=fractional();
            const auto passes=covered_field_passes-start,draws=covered_field_draws-draw_start;
            if (passes!=1 || draws!=2)
                throw std::runtime_error("two adjacent fractional Qmaps require one pass and two draws, observed "+
                    std::to_string(passes)+" passes and "+std::to_string(draws)+" draws");
            need(folded.exact.back()==z-1 && folded.depth.back()==(float(z)-.5f)*depth_unit,
                 "a Qmap leaves independent raw and raster depth outside its footprint");
            g_gpu.covered_field_module=nullptr;
            const auto separate=fractional();
            g_gpu.covered_field_module=module;
            need(same_planes(folded,separate) &&
                 folded.depth[at(12,12)]==(float(z)+.5f)*depth_unit && folded.depth[pass]==float(z)*depth_unit &&
                 folded.depth[fail]==(float(z)-.5f)*depth_unit,
                 "Qmap occlusion and alpha failure retain fractional D32 and its later R32 export");
        }
        return;
    }

    // A color-only ALWAYS pass must paint even behind an existing occluder
    // and leave every stored depth sample untouched.
    Layer color_only=base;
    color_only.compare=1;color_only.zwrite=false;color_only.z=z-2;color_only.color=0x80e21b56u;
    auto overlay=recipe(color_only,format,101);
    const auto painted=draw(&overlay);
    need(std::ranges::equal(painted.depth,without_sprite.depth,[](float x,float y) {
        return std::bit_cast<unsigned>(x)==std::bit_cast<unsigned>(y);
    }),"color-only ALWAYS leaves D32 bitwise unchanged");
    need(painted.color[pass]!=without_sprite.color[pass] &&
         painted.color[blocked]!=without_sprite.color[blocked],
         "color-only ALWAYS paints through existing depth");

    // A one-pass rectangle can share an indirect program with triangles.
    // Its conservative raster bound deliberately exceeds its exact Z;
    // neither strict comparison nor the stored D32 may use that bound.
    Layer solid=base;
    solid.z=z;solid.compare=3;solid.color=0x80e21b56u;
    auto flat=recipe(solid,format,102);
    auto flat_mesh=std::make_shared<scene_source::WorldGeometry>(*flat.source.geometry);
    flat_mesh->topology=scene_source::WorldTopology::rectangle;
    flat_mesh->vertices[1]=flat_mesh->vertices[4];
    flat_mesh->vertices.resize(2);flat_mesh->count=2;
    flat.source.geometry=flat_mesh;
    flat.source.space=scene_source::WorldSpace::billboard;
    flat.source.source.kind=scene_source::qmap_rectangle;
    flat.source.prim=(flat.source.prim&~7u)|6u|256u;
    flat.state.prim=flat.source.prim;
    const auto one_pass=draw(&flat);
    need(one_pass.depth[pass]==z*depth_unit &&
         one_pass.depth[blocked]==(z+1)*depth_unit &&
         one_pass.color[pass]!=without_sprite.color[pass] &&
         one_pass.color[blocked]==without_sprite.color[blocked],
         "one-pass rectangle uses exact late GREATER depth, not the conservative bound");

    for (const unsigned kind:{0u,2u,4u}) {
        sprite.source.instance+=1;
        sprite.source.resource=scene_source::field_qmap_resource|(std::uint64_t(kind)<<48)|100u;
        need(same_color_depth(draw(&sprite),baseline),"Qmap resource kinds preserve RGBA8 and D32 bitwise");
    }

    auto &projection=sprite.source.source.camera.projection;
    projection[0][3]=0.1f;
    projection[3][3]=-1.f;
    sprite.source.resource=100;
    const auto near_reference=draw(&sprite);
    sprite.source.resource=scene_source::field_qmap_resource|100u;
    need(same_color_depth(draw(&sprite),near_reference),"Qmap across the near plane preserves reference color and depth");
    std::cout<<"PASS Qmap kinds 0/2/4 and near-plane crossing: bitwise RGBA8/D32; dual="
             <<(format==PSMCT32)<<" extent="<<physical_w<<"x"<<physical_h<<'\n';
}

void fogged_screen_ordered_color() {
    auto texture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,2,2,1);
    const std::array colors{0x90e07b41u,0x4ff09064u,0xff17d9f0u,0x40cb7d38u};
    const At1VkRgba8MipData mip{colors.data(),colors.size()};
    need(at1VkUploadRgba8MipChain(g_device,texture->texture,1,&mip),"upload fogged ordered blend source");
    const auto render=[&](bool enabled,unsigned format,unsigned mask) {
        auto planes=make_gen(width,height,width,height);
        const auto target=::at1::vulkan_scene::VisualTarget::retain({1,width,height},1,planes->color,planes->depth,mask);
        auto &raster=ensure_visual_target_planes(*target);
        const bool supported=g_gpu.local_color_pl && g_gpu.screen_pair_layout &&
            raster.supports_ordered_feedback(target->color(),target->depth());
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        scene.clear={91,38,66,153};
        for (unsigned index=0;index<3;++index) {
            OwnedScene::RasterSetup setup{};
            setup[0]=0xea0fu;setup[3]=PSMCT24;setup[6]=format;setup[7]=0x48100u;
            setup[15]=1u|(1u<<8);setup[21]=0x81c38bu;setup[23]=mask;setup[32]=110u+index*190u;
            setup[raster_word::sloped_depth]=1u;
            OwnedScene::Draw draw{};
            draw.texture=texture;draw.destination=true;draw.run.shapes=1;draw.run.vertices=3;
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            auto &look=draw.run.look;
            look=classify(setup.data(),true);
            look.stock_level_zero=true;look.sloped_depth=true;
            need(look.native_compose && look.zwrite && !look.ztest && look.mask==7,
                 "authored CT24 additive triangle writes depth unconditionally");
            const auto vertex=[&](float x,float y,float dz,float u,float v,unsigned i) {
                return Vtx{x,y,dz,175.f+float(i*30),210.f,160.f,float(250u-index*50u),
                    u,v,1.f+float(i)*.125f,float(55u+i*70u),0};
            };
            const float x=4.5f+float(index)*4.f;
            const std::array points{vertex(x,3.5f,0.f,.1f,.1f,0),
                vertex(x+33.f,5.5f,110.f,1.7f,.2f,1),vertex(x+2.f,32.5f,173.f,.3f,1.8f,2)};
            scene.hold_draw(draw,setup.data(),points);
            const auto &held=std::get<OwnedScene::Draw>(scene.actions.back());
            const auto &w=scene.setup_for(held);
            need(paired_screen_draw(scene,held,w,target->color()),"admit one raw additive covered sample");
            auto invalid=held;invalid.run.shapes=2;
            need(!paired_screen_draw(scene,invalid,w,target->color()),"overlapping command has no single-sample proof");
            invalid=held;invalid.self_source=true;
            need(!paired_screen_draw(scene,invalid,w,target->color()),"texture self-feedback stays on the old path");
        }
        auto encoder=at1VkBeginEncoding(g_device);
        const auto layout=g_gpu.screen_pair_layout;
        if (!enabled)g_gpu.screen_pair_layout=nullptr;
        const auto prior=world_local_feedback_passes;
        measure_world=true;world_color_copies=world_depth_copies=0;
        const bool recorded=scene.record_at(1,encoder,*target);
        measure_world=false;g_gpu.screen_pair_layout=layout;
        need(recorded,"record three overlapping fogged Screen triangles");
        need((world_local_feedback_passes>prior)==(enabled && supported),
             "use the selected ordered Vulkan attachment path");
        need(world_color_copies==(enabled && supported ? 0u : 3u) && !world_depth_copies,
             "only the certified ordered path drops the old RGB snapshots");
        auto &depth=*visual_target_planes(*target)->depth_owner;
        depth.ensure_integer(encoder,width,height,target->depth());
        const auto result=read(encoder,target->color(),planes->depth,width,height,depth.integer);
        scene.recording_submitted(*target);
        return result;
    };
    for(const auto &[format,mask]:std::array<std::pair<unsigned,unsigned>,2>{{
            {PSMZ16S,0xffffu},{PSMZ24,0xffffffu}}}) {
        const auto reference=render(false,format,mask),device=render(true,format,mask);
        const auto hit=10u*width+20u;
        need(reference==device && device.exact[hit]>490u &&
             device.depth[hit]==device.exact[hit]*depth_unit &&
             device.color[hit]!=device.color.back() && ((device.color[hit]>>24)==153u),
             "fogged RGB addition, alpha mask and exact overlapping Z agree on both routes");
    }
    std::puts("PASS fogged Screen attachment reads: no RGB snapshots, exact RGBA/R32/D32 for overlapping CT24");
}


void screen_disjoint_fb_only() {
    auto texture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,2,1,1);
    const std::array texels{0x80e0c011u,0x203060a0u};
    const At1VkRgba8MipData mip{texels.data(),texels.size()};
    need(at1VkUploadRgba8MipChain(g_device,texture->texture,1,&mip),"upload mixed Screen alpha");
    auto background_gen=make_gen(width,height,width,height);
    auto clear_encoder=at1VkBeginEncoding(g_device);
    need(background_gen->depth_owner->allocate_integer(width,height,0,clear_encoder),
         "allocate independent Screen seed depth");
    At1VkRenderPassColorAttachment colors[2]{At1VkRenderPassColorAttachment{},At1VkRenderPassColorAttachment{}};
    colors[0].view=background_gen->color;
    colors[0].clearValue={36./255.,48./255.,64./255.,149./255.};
    colors[1].view=background_gen->depth_owner->integer;colors[1].clearValue.uint32[0]=183;
    for(auto &color:colors){color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;}
    auto depth=At1VkRenderPassDepthStencilAttachment{};
    depth.view=background_gen->depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
    depth.depthClearValue=183.5*depth_unit;
    auto desc=At1VkRenderPassDescriptor{};
    desc.colorAttachments=colors;desc.colorAttachmentCount=2;desc.depthStencilAttachment=&depth;
    const auto pass=at1VkEncoderBeginRenderPass(clear_encoder,&desc);
    need(pass,"clear independent fractional Screen seed");at1VkRenderPassEnd(pass);submit(clear_encoder);
    auto seed=std::make_shared<OwnedScene::Seed>();
    seed->color=background_gen->color;seed->depth=background_gen->depth;seed->exact=background_gen->depth_owner->integer;
    for(auto plane:{seed->color,seed->depth,seed->exact})at1VkTextureAddRef(plane);
    seed->authority=DepthAuthority::paired;seed->z16_range=seed->z24_range=true;seed->exact_float_view=false;

    const auto render=[&](unsigned arrangement,bool barriers,bool local) {
        auto planes=make_gen(width,height,width,height);
        const auto target=::at1::vulkan_scene::VisualTarget::retain({1,width,height},planes->id,planes->color,planes->depth,0xffffu);
        OwnedScene scene;scene.device=g_device;scene.continuity=1;scene.projection=1.f;scene.seed=seed;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        const std::array<std::array<unsigned,4>,3> xs{{{2,20,38,2},{2,14,26,38},{2,20,4,43}}};
        const std::array zs{400u,300u,250u,500u};
        for(unsigned i=0;i<4;++i) {
            OwnedScene::RasterSetup setup{};
            setup[0]=0xaa1au|64u;setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[7]=0x44215u;
            setup[8]=64;setup[15]=1u;setup[23]=0xffffu;setup[32]=zs[i];
            OwnedScene::Draw draw{};draw.texture=texture;draw.destination=true;draw.run.shapes=1;draw.run.vertices=6;
            draw.run.snapshot_afail=1;
            draw.run.look=classify(setup.data(),true);draw.run.look.stock_level_zero=true;
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            need(draw.run.look.two_pass && draw.run.look.native_compose && draw.run.look.zwrite,
                 "fixture exercises both framebuffer-only coverage gates");
            const auto v=[&](float x,float y,float u) {
                return Vtx{x,y,float(zs[i])*depth_unit,float(64+i*32),128,128,128,u,8,1,0,0};
            };
            const float x=float(xs[arrangement][i]),y=arrangement==0 && i==3 ? 26.f:2.f;
            const std::array vertices{v(x,y,0),v(x+12,y,32),v(x,y+12,0),
                                      v(x+12,y,32),v(x+12,y+12,32),v(x,y+12,0)};
            if(barriers && i)scene.actions.emplace_back(OwnedScene::Canvas{});
            scene.hold_draw(draw,setup.data(),vertices);
            const auto &held=std::get<OwnedScene::Draw>(scene.actions.back());
            need(paired_screen_draw(scene,held,scene.setup_for(held),target->color()),
                 "fixture cell qualifies for paired Screen attachment reads");
        }
        auto encoder=at1VkBeginEncoding(g_device);
        auto &raster=ensure_visual_target_planes(*target);
        const bool supports=g_gpu.local_color_pl && g_gpu.screen_pair_layout &&
            raster.supports_ordered_feedback(target->color(),target->depth());
        const auto layout=g_gpu.screen_pair_layout;if(!local)g_gpu.screen_pair_layout=nullptr;
        const auto before=world_raster_draws;measure_world=true;
        const bool recorded=scene.record_at(1,encoder,*target);
        measure_world=false;g_gpu.screen_pair_layout=layout;
        need(recorded,"record split Screen cells");
        const auto draws=world_raster_draws-before;
        auto &z=*visual_target_planes(*target)->depth_owner;
        z.ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),planes->depth,width,height,z.integer);
        scene.recording_submitted(*target);
        return std::tuple{std::move(pixels),draws,supports};
    };
    for(unsigned arrangement=0;arrangement<3;++arrangement) {
        const auto [reference,isolated,supported]=render(arrangement,true,true);
        const auto [grouped,calls,_]=render(arrangement,false,true);
        const auto [snapshot,unused,also]=render(arrangement,true,false);
        need(same_planes(grouped,reference) && same_planes(grouped,snapshot),
             "disjoint, edge-adjacent and non-neighbor overlapping cells preserve exact RGBA8/R32/D32");
        need(grouped.exact.front()==183 && grouped.depth.front()==183.5f*depth_unit &&
             std::ranges::count(grouped.exact,400u)>0 &&
             grouped.color[width*5+10]!=grouped.color.front(),
             "fixture covers alpha pass, fractional depth preservation and color writes");
        if(supported) {
            const unsigned expected=arrangement==2 ? 4u:2u;
            if(isolated!=8 || calls!=expected)
                throw std::runtime_error("Screen split grouping expected 8 -> "+std::to_string(expected)+
                    ", observed "+std::to_string(isolated)+" -> "+std::to_string(calls));
        }
        std::printf("SCREEN_FB_ONLY arrangement=%u calls=%u -> %u local=%u\n",arrangement,
            unsigned(isolated),unsigned(calls),unsigned(supported));
    }
    std::puts("PASS disjoint Screen FB_ONLY draws: exact color, raw Z and fractional D32; overlap splits.");
}

void opaque_screen_depth() {
    auto planes=make_gen(width,height,width,height);
    const auto target=::at1::vulkan_scene::VisualTarget::retain({1,width,height},1,planes->color,planes->depth,0xffffu);
    const std::array texels{0x80e0c011u,0x803060a0u};
    const At1VkRgba8MipData mip{texels.data(),texels.size()};
    auto seed=std::make_shared<OwnedScene::Seed>();
    auto background=make_gen(width,height,width,height);
    seed->color=background->color;at1VkTextureAddRef(seed->color);
    seed->known_depth=SeedDepthValue{183,true};
    auto clear_encoder=at1VkBeginEncoding(g_device);clear(clear_encoder,*background);submit(clear_encoder);
    const auto render=[&](unsigned alpha,bool native,bool readable,bool seeded=false,bool fade=false,bool linear=false) {
        auto image=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,2,1,1);
        need(at1VkUploadRgba8MipChain(g_device,image->texture,1,&mip),"upload stock Screen texture");
        if (native)image->alpha=pc_material::AlphaRange::constant(128);
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        scene.clear={36,48,64,149};
        if (seeded)scene.seed=seed;
        // Adjacent and overlapping strips, two nonzero source depths, and
        // an untouched margin expose errors in all three framebuffer planes.
        for (unsigned i=0;i<3;++i) {
            const auto z=seeded ? 0u : i==1 ? 0xf001u : 0x79abu;
            OwnedScene::RasterSetup setup{};
            setup[0]=fade ? 0xaa08u : 0xaa1au;setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[7]=0x44100;
            setup[15]=1u; // two texels, one row
            if (linear) setup[0]|=16384u;
            setup[23]=0xffffu;setup[32]=z;
            OwnedScene::Draw draw{};
            if (!fade)draw.texture=image;
            draw.destination=true;draw.run.shapes=1;draw.run.vertices=6;
            auto &look=draw.run.look;
            look.native_compose=look.zwrite=true;look.mask=7;
            look.ct24_depth_sprite=fade && native;
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            const auto vertex=[&](float x,float y) {
                return Vtx{x,y,float(z)*depth_unit,float(64+i*32),128,128,float(alpha),16,8,1,0,0};
            };
            const float x=i==2 ? 16.f : 0.5f+float(i*20);
            const float y=i==2 ? 6.f : 0.f;
            const std::array vertices{vertex(x,y),vertex(x+20,y),vertex(x,y+20),
                                      vertex(x+20,y),vertex(x+20,y+20),vertex(x,y+20)};
            scene.hold_draw(draw,setup.data(),vertices);
            if (!native) std::get<OwnedScene::Draw>(scene.actions.back()).run.look.ct24_depth_sprite=false;
        }
        const auto encoder=at1VkBeginEncoding(g_device);
        measured_sprite_target=target->color();sprite_color_copies=0;
        auto local=g_gpu.local_color_pl;
        if (!readable)g_gpu.local_color_pl=nullptr;
        need(scene.record_at(1,encoder,*target),"record depth-writing Screen strips");
        g_gpu.local_color_pl=local;
        measured_sprite_target=nullptr;
        const bool copied=!native || (alpha!=128 && !(local && readable));
        need((sprite_color_copies>0)==copied,"ordered Screen blend consumes the current destination sample in place");
        if (copied && !readable)
            need(sprite_color_copies==(native ? 2u : 3u),
                 "adjacent strips share a snapshot while the overlapping strip observes their blended RGB");
        visual_target_planes(*target)->depth_owner->ensure_integer(encoder,width,height,target->depth());
        auto result=read(encoder,target->color(),planes->depth,width,height,visual_target_planes(*target)->depth_owner->integer);
        scene.recording_submitted(*target);
        return result;
    };
    for (unsigned alpha:{0u,47u,128u,229u}) {
        const auto control=render(alpha,false,false);
        for (bool readable:{false,true}) {
            const auto direct=render(alpha,true,readable);
            need(direct==control,
                 "depth-writing Screen strips retain RGBA, raw Z, and D32");
            need(direct.exact[25]==0xf001u && direct.exact[width*7+25]==0x79abu &&
                 direct.exact[width-1]==0 && (direct.color[25]>>24)==149u &&
                 direct.depth[25]==0xf001u*depth_unit,"masked alpha and covered depth samples");
        }
    }
    for(unsigned alpha:{0u,47u}) {
        const auto reference=render(alpha,false,false,false,true);
        const auto fade=render(alpha,true,true,false,true);
        need(fade==reference,
             "untextured Screen fades preserve exact RGBA, R32 and D32");
    }
    // u=1 lies halfway between the two texel centres. The unfiltered
    // depth path must not eat the neighbouring tap of a textured fade.
    const auto filtered=render(47,true,true,false,false,true);
    need(filtered==render(47,false,false,false,false,true) && filtered.color!=render(47,true,true).color,
         "CT24 linear depth sprites preserve both taps, masked alpha, raw Z and D32");
    const auto seeded_control=render(47,false,false,true),seeded=render(47,true,true,true);
    need(seeded==seeded_control && seeded.exact[25]==0 && seeded.exact[width-1]==183,
         "zero-depth sprites overwrite covered seed depth while retaining its margin");
    if (g_gpu.local_color_pl) {
        const auto tint=[&](bool local) {
            OwnedScene scene;
            scene.device=g_device;scene.continuity=1;scene.projection=1.f;
            scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
            scene.clear={36,48,64,149};
            OwnedScene::RasterSetup setup{};
            setup[0]=0xaa29u;setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[7]=0x44100u;setup[23]=0xffffu;
            OwnedScene::Draw draw{};
            draw.destination=true;draw.run.shapes=1;draw.run.vertices=3;
            draw.run.look.native_compose=true;draw.run.look.mask=7;
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            const std::array<Vtx,3> corners{{
                {0,0,0,240,15,12,0,0,0,1,0,0},
                {float(width),0,0,3,180,60,128,0,0,1,0,0},
                {0,float(height),0,5,30,160,240,0,0,1,0,0}}};
            scene.hold_draw(draw,setup.data(),corners);
            auto encoder=at1VkBeginEncoding(g_device);
            const auto layout=g_gpu.local_color_pl;
            if (!local) g_gpu.local_color_pl=nullptr;
            const bool recorded=scene.record_at(1,encoder,*target);
            g_gpu.local_color_pl=layout;
            need(recorded,"record Gouraud CT24 source-over triangle");
            visual_target_planes(*target)->depth_owner->ensure_integer(encoder,width,height,target->depth());
            auto pixels=read(encoder,target->color(),planes->depth,width,height,
                             visual_target_planes(*target)->depth_owner->integer);
            scene.recording_submitted(*target);
            return pixels;
        };
        const auto direct=tint(true),snapshot=tint(false);
        need(direct==snapshot &&
             direct.color[width*4+4]!=direct.color.back(),
             "CT24 local tint matches snapshot blending with interpolated alpha above and below unity");
    }
    auto texture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,1,1,1);
    const At1VkRgba8MipData single{&texels[1],1};
    need(at1VkUploadRgba8MipChain(g_device,texture->texture,1,&single),"upload raw triangle texture");
    const auto triangles=[&](bool descending,bool barrier,bool pull_edge,bool depth_test) {
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;scene.seed=seed;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        const std::array<unsigned,3> first=descending ? std::array{0u,1u,3u} : std::array{0u,1u,2u};
        const std::array<unsigned,3> second=descending ? std::array{0u,2u,3u} : std::array{2u,1u,3u};
        for (unsigned i=0;i<3;++i) {
            const unsigned z=depth_test ? 514u-i*157u : 200u+i*157u;
            OwnedScene::RasterSetup setup{};
            setup[0]=0xaa1au;setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[7]=0x44100;
            setup[23]=0xffffu;setup[32]=z;
            if (depth_test) { setup[0]|=64u;setup[7]=0x44215;setup[8]=64; } // GEQUAL Z and framebuffer-only alpha failure
            OwnedScene::Draw draw{};
            draw.texture=texture;draw.destination=true;draw.run.shapes=1;draw.run.vertices=3;
            draw.run.look=classify(setup.data(),true);
            if (draw.run.look.two_pass) draw.run.counts={3};
            draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            std::array<Vtx,3> vertices;
            // Both diagonals lie on sample centers, with the outer rectangle
            // also on half-pixel boundaries. Draw 3 overlaps Draw 1 exactly.
            const auto &order=i==1 ? second : first;
            for (unsigned n=0;n<3;++n) {
                float x=6.5f+float(order[n]&1u)*20.f;
                const float y=7.5f+float(order[n]>>1)*20.f;
                if (pull_edge && i==1 && n==0)x+=2;
                vertices[n]={x,y,float(z)*depth_unit,float(48+i*71),128,94,(depth_test && i!=1) ? 96.f : 47.f,8,8,1,0,0};
            }
            if (barrier && i)scene.actions.emplace_back(OwnedScene::Canvas{});
            scene.hold_draw(draw,setup.data(),vertices);
        }
        auto encoder=at1VkBeginEncoding(g_device);
        measure_world=true;world_color_copies=world_depth_copies=0;
        OwnedScene::RasterStats stats{};
        need(scene.record(1,encoder,*target,nullptr,{},nullptr,nullptr,&stats),"record adjacent raw Screen triangles");
        measure_world=false;
        const auto expected=barrier || pull_edge ? 3u : 2u;
        need(world_color_copies==expected && world_depth_copies==(depth_test ? expected : 0u),
             "only matching opposite diagonal halves can share the previous RGB and Z");
        if (depth_test) need(stats.joined==3u-expected,
             "only sample-disjoint Screen triangles may share both FB_ONLY passes");
        visual_target_planes(*target)->depth_owner->ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),planes->depth,width,height,visual_target_planes(*target)->depth_owner->integer);
        scene.recording_submitted(*target);
        return pixels;
    };
    for (bool descending:{false,true}) for (bool pull_edge:{false,true}) for (bool depth_test:{false,true}) {
        const auto reference=triangles(descending,true,pull_edge,depth_test),paired=triangles(descending,false,pull_edge,depth_test);
        need(reference==paired &&
             paired.exact[0]==183 && std::ranges::count(paired.exact,514u)>0 &&
             (depth_test ? std::ranges::count(paired.exact,200u)==0 : std::ranges::count(paired.exact,357u)>0),
             "both diagonals retain every blended pixel and both depth planes over nonzero prior Z");
    }

    // Battle capture: a separate RGB8+A1 image feeds overlapping CT24
    // triangles. The third fragment loses GEQUAL to the second one.
    const auto capture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,2,2,1);
    const std::array pattern{0x80e03112u,0x000319e7u,0x00b73244u,0x8018d05du};
    const At1VkRgba8MipData pattern_mip{pattern.data(),pattern.size()};
    need(at1VkUploadRgba8MipChain(g_device,capture->texture,1,&pattern_mip),"upload capture chart");
    const auto bank=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,width,height,1);
    std::vector<unsigned> stripes(width*height);
    for (unsigned i=0;i<stripes.size();++i) stripes[i]=pattern[i%pattern.size()];
    const At1VkRgba8MipData bank_mip{stripes.data(),stripes.size()};
    need(at1VkUploadRgba8MipChain(g_device,bank->texture,1,&bank_mip),"upload independent bank pixels");
    const auto vortex=[&](bool linear,bool compare,bool local) {
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;scene.seed=seed;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        // The first step tests incoming depth; following steps overwrite
        // it. Both draw an independent CT24 bank before the RGB8+A1 grid.
        const auto modes=compare ? 0x44200u : 0x44100u;
        const auto flags=0xaa1au|(linear ? 16384u : 0u);
        const auto surface=linear ? SurfaceSampling::level_zero : SurfaceSampling::fixed_point;
        {
            OwnedScene::RasterSetup w{};
            w[0]=flags;w[3]=PSMCT24;w[6]=PSMZ16S;w[7]=modes;
            w[14]=PSMCT24;w[20]=128;w[23]=65535;w[raster_word::source_flags]=8;
            w[raster_word::depth]=201;
            OwnedScene::Draw draw{};
            draw.source=bank->texture;draw.destination=true;
            auto &run=draw.run;
            run.shapes=1;run.vertices=6;run.scissor[2]=width;run.scissor[3]=height;
            run.look=classify(w.data(),true);run.look.surface_sampling=surface;
            const auto corner=[](float x,float y) {
                return Vtx{x,y,201*depth_unit,128,128,128,71,x*16,y*16,1,0,0};
            };
            const std::array quad{corner(0,0),corner(width,0),corner(0,height),
                corner(width,0),corner(width,height),corner(0,height)};
            scene.hold_draw(draw,w.data(),quad);
            need(paired_screen_draw(scene,draw,w,target->color()),"one physical bank quad");
            scene.held_vertices[3].x-=1;
            need(!paired_screen_draw(scene,draw,w,target->color()),"overlapping bank triangles retain snapshots");
            scene.held_vertices[3]=quad[3];
        }
        for (unsigned z:{250u,400u,310u}) {
            OwnedScene::RasterSetup w{};
            w[0]=flags;w[3]=PSMCT24;w[6]=PSMZ16S;w[7]=modes;
            w[14]=PSMCT16S;w[15]=0x101;w[20]=0x8040;w[23]=65535;
            w[raster_word::source_flags]=4096;w[raster_word::depth]=z;
            w[raster_word::chart+2]=w[raster_word::chart+3]=2;
            w[raster_word::chart+5]=PSMCT16|kNativeFullRgb;
            OwnedScene::Draw draw{};
            draw.source=capture->texture;draw.destination=true;
            auto &run=draw.run;
            run.shapes=1;run.vertices=3;run.scissor[2]=width;run.scissor[3]=height;
            run.look=classify(w.data(),true);
            run.look.surface_sampling=surface;
            need(paired_screen_draw(scene,draw,w,target->color()) && !paired_screen_draw(scene,draw,w,draw.source),
                 "external capture only, no source feedback");
            const auto corner=[&](float x,float y,float u,float v) {
                return Vtx{x,y,float(z)*depth_unit,128,128,128,87,u,v,1,0,0};
            };
            const std::array vertices{corner(-3,6,0,0),corner(53,1,32,0),corner(9,43,0,32)};
            scene.hold_draw(draw,w.data(),vertices);
        }
        auto encoder=at1VkBeginEncoding(g_device);
        const auto layout=g_gpu.screen_pair_layout;
        if(!local)g_gpu.screen_pair_layout=nullptr;
        const auto before=world_local_feedback_passes;
        measure_world=true;world_color_copies=world_depth_copies=0;
        const bool recorded=scene.record_at(1,encoder,*target);
        measure_world=false;g_gpu.screen_pair_layout=layout;
        need(recorded,"record capture triangles");
        const auto paired=world_local_feedback_passes-before;
        need(bool(paired)==bool(local && layout),"capture must exercise the selected Vulkan attachment path");
        const auto expected=local && layout ? 0u : 4u;
        need(world_color_copies==expected && world_depth_copies==(compare ? expected : 0u),"capture destination copies");
        std::printf("BATTLE_CAPTURE filter=%s z=%s paired_passes=%u color_copies=%u depth_copies=%u\n",
                    linear ? "linear" : "point",compare ? "gequal" : "always",paired,world_color_copies,world_depth_copies);
        auto &depth=*visual_target_planes(*target)->depth_owner;
        depth.ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),planes->depth,width,height,depth.integer);
        scene.recording_submitted(*target);
        return pixels;
    };
    if(!g_gpu.screen_pair_layout)std::puts("SKIP battle capture paired inputs: only snapshots are available.");
    for(bool linear:{false,true}) for(bool compare:{false,true}) {
        const auto saved=vortex(linear,compare,false),ordered=vortex(linear,compare,true);
        need(saved==ordered && saved.exact[10*width+10]==(compare ? 400u : 310u) && saved.exact.back()==201 &&
             saved.color.back()!=saved.color[saved.color.size()-2] &&
             saved.color[10*width+10]!=saved.color.back(),"capture RGBA8/R32/D32, bank stripes and overlap");
    }

    // Source alpha of the initial masked Screen draw is 128. An imported
    // physical framebuffer can still have a different alpha at every pixel.
    std::vector<unsigned> seeded_colors(width*height);
    for (unsigned i=0;i<seeded_colors.size();++i)
        seeded_colors[i]=0x407020u|((i&1 ? 151u : 39u)<<24);
    const At1VkRgba8MipData colors{seeded_colors.data(),seeded_colors.size()};
    need(at1VkUploadRgba8MipChain(g_device,seed->color,1,&colors),"upload varied CT24 seed alpha");
    const auto opening=[&](bool over,bool seeded,bool control,bool black,bool middle_color=false) {
        OwnedScene scene;
        scene.device=g_device;scene.continuity=1;scene.projection=1.f;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;
        scene.clear={std::uint8_t(black ? 0 : 81),0,0,87};
        if (seeded)scene.seed=seed;
        const auto ink=[&](bool source_over,float red) {
            OwnedScene::RasterSetup setup{};
            setup[0]=source_over ? 0xaa08u : 0xa00u;setup[7]=source_over ? 0x44100u : 0x100u;
            setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[23]=0xffffu;
            OwnedScene::Draw draw{};
            draw.run.look=classify(setup.data(),false);
            draw.destination=draw.run.look.native_compose;
            draw.run.vertices=6;draw.run.shapes=1;draw.run.scissor[2]=width;draw.run.scissor[3]=height;
            const auto p=[&](float x,float y) {return Vtx{x,y,0,red,0,0,128,0,0,1,0,0};};
            const std::array quad{p(3,2),p(24,2),p(3,19),p(24,2),p(24,19),p(3,19)};
            scene.hold_draw(draw,setup.data(),quad);
        };
        ink(over,0);
        if (middle_color)ink(false,95);
        ink(!over,0);
        const auto first=at1VkBeginEncoding(g_device);
        scene.prepare_source();
        need(scene.geometry->black_clear_prefix==(middle_color ? 1u : 2u),
             "black zero Screen is independent of preserved destination alpha");
        need(at1VkEncoderSealPendingUploads(first),"seal the first consumer of the immutable geometry");
        at1VkEncoderRelease(first);
        const auto encoder=at1VkBeginEncoding(g_device);
        if (control) {
            auto normal=std::make_shared<OwnedScene::Geometry>(*scene.geometry);
            normal->black_clear_prefix=0;scene.geometry=normal;
        }
        measure_world=true;
        const auto before=world_raster_draws;
        need(scene.record_at(1,encoder,*target),"record black zero Screen");
        measure_world=false;
        need((before==world_raster_draws)==(black && !seeded && !control && !middle_color),
             "only a fresh identical black clear removes the raster");
        visual_target_planes(*target)->depth_owner->ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),target->depth(),width,height,visual_target_planes(*target)->depth_owner->integer);
        scene.recording_submitted(*target);
        return pixels;
    };
    for (bool over:{false,true}) {
        const auto clear=opening(over,false,false,true),reference=opening(over,false,true,true);
        need(clear==reference &&
             clear.color.front()==(87u<<24),"folding a partial black Screen retains RGBA, R32 and D32");
        const auto barrier=opening(over,false,false,true,true),complete=opening(over,false,true,true,true);
        need(barrier==complete,
             "a different middle writer ends the black prefix before the following Screen draw");
        const auto imported=opening(over,true,false,true),colored=opening(over,false,false,false);
        const auto inside=width*5+7;
        need(imported.color[inside]==(seeded_colors[inside]&0xff000000u) &&
             imported.color.front()==seeded_colors.front() && imported.exact[inside]==0 &&
             imported.exact.front()==183 && imported.depth[inside]==0.f && imported.depth.front()==183*depth_unit &&
             colored.color.front()==((87u<<24)|81u) && colored.color[inside]==(87u<<24),
             "the same draw resets covered seed Z, preserves variable alpha and paints a colored clear");
    }
}

void screen_level_zero_pixels() {
    OwnedScene::RasterSetup setup{};
    setup[0]=2u;setup[25]=4u|32u;
    need(screen_uses_decoded_level_zero(setup.data(),false,false),"point atlas and bounded linear charts retain level zero");
    for (unsigned chart:{4194304u,4096u,8u,16u}) {
        setup[25]=chart;
        need(!screen_uses_decoded_level_zero(setup.data(),false,false),"attachment and feedback charts retain their own sampler");
    }
    setup[25]=0;setup[36]=1;
    need(!screen_uses_decoded_level_zero(setup.data(),false,false),"mip filtering retains all levels");
    setup[36]=0;
    need(!screen_uses_decoded_level_zero(setup.data(),true,false) &&
         !screen_uses_decoded_level_zero(setup.data(),false,true),"replacement and anisotropic sampling retain their full footprints");
    auto planes=make_gen(width,height,width,height);
    const auto target=::at1::vulkan_scene::VisualTarget::retain({1,width,height},1,planes->color,planes->depth,0xffffu);
    auto back=make_gen(width,height,width,height);
    auto seed=std::make_shared<OwnedScene::Seed>();
    seed->color=back->color;at1VkTextureAddRef(seed->color);seed->known_depth=SeedDepthValue{19,true};
    const auto clear_encoder=at1VkBeginEncoding(g_device);clear(clear_encoder,*back);submit(clear_encoder);
    const std::array<unsigned,8> texels{0x00727a44u,0x803148f9u,0x3f38be31u,0xe9217c88u,
                                        0xc9582430u,0x40712d01u,0x818ef937u,0x06401030u};
    auto image=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,4,2,1);
    const At1VkRgba8MipData mip{texels.data(),texels.size()};
    need(at1VkUploadRgba8MipChain(g_device,image->texture,1,&mip),"upload indexed color and alpha samples");
    const auto render=[&](bool stock,bool linear,bool fixed_uv,bool depth_write) {
        setup={};
        setup[0]=2u|4u|8u|64u|512u|2048u|8192u;
        if (linear) setup[0]|=16384u;
        if (fixed_uv) setup[0]|=16u;
        if (!depth_write) setup[0]|=32u;
        setup[3]=PSMCT24;setup[6]=PSMZ16;setup[7]=0x44215u;setup[8]=64u;
        setup[14]=19;setup[15]=0x102;setup[21]=0x805036;setup[23]=0xffffu;setup[32]=245u;
        OwnedScene scene;scene.device=g_device;scene.continuity=1;scene.projection=1.f;
        scene.width=scene.logical_w=width;scene.height=scene.logical_h=height;scene.seed=seed;
        OwnedScene::Draw draw{};draw.texture=image;draw.destination=true;
        auto &run=draw.run;run.shapes=1;run.vertices=3;run.scissor[2]=width;run.scissor[3]=height;
        run.look=classify(setup.data(),true);run.look.stock_level_zero=stock;
        run.look.sloped_depth=linear && depth_write;setup[33]=run.look.sloped_depth;
        if (run.look.two_pass) run.counts={3};
        const auto vertex=[&](float x,float y,float u,float v,float fog) {
            const float q=fixed_uv ? 1.f : 0.75f;
            return Vtx{x,y,run.look.sloped_depth ? 0.f : 245.f*depth_unit,97,119,84,128,fixed_uv ? 16*u : u*q/4,
                fixed_uv ? 16*v : v*q/2,q,fog,0};
        };
        const std::array tri{vertex(3.5f,2.5f,-1.25f,.25f,29),vertex(57.5f,8.5f,8.5f,-.5f,189),
                             vertex(17.5f,43.5f,.5f,5.7f,89)};
        scene.hold_draw(draw,setup.data(),tri);
        const auto encoder=at1VkBeginEncoding(g_device);
        need(scene.record_at(1,encoder,*target),"record projected raw Screen texture");
        visual_target_planes(*target)->depth_owner->ensure_integer(encoder,width,height,target->depth());
        auto pixels=read(encoder,target->color(),planes->depth,width,height,visual_target_planes(*target)->depth_owner->integer);
        scene.recording_submitted(*target);
        return pixels;
    };
    for (bool linear:{false,true}) for (bool fixed_uv:{false,true}) for (bool write:{false,true}) {
        const auto full=render(false,linear,fixed_uv,write),stock=render(true,linear,fixed_uv,write);
        need(full==stock &&
             std::ranges::any_of(stock.color,[&](unsigned c){return c!=stock.color.front();}) &&
             bool(std::ranges::count(stock.exact,245u))==write,
             "point/bilinear Screen textures preserve projected UV, coverage, fog, blends and both depth planes");
    }
}

// A changed label underneath translucent full-screen ink must repaint the
// overlapping samples exactly once, including non-workgroup-aligned edges.
enum class DamageFixture { Canvas, Screen, DistantScreen };
void canvas_damage_pixels(DamageFixture fixture) {
    const bool raw_screen=fixture!=DamageFixture::Canvas;
    const bool distant=fixture==DamageFixture::DistantScreen;
    const unsigned w=raw_screen ? 2560 : width,h=raw_screen ? 1440 : height;
    const unsigned logical_w=raw_screen ? 640 : w,logical_h=raw_screen ? 360 : h;
    scene_reset(true);
    scene_extent(w,h,logical_w,logical_h);
    const auto state=gpu::state(0,PSMCT32,logical_w,logical_h);
    initialize_fixture_target(state);
    gpu::wait_idle();
    using Box=scene_snapshot_batch::Rect;
    constexpr Box patch{19,13,5,3},raster_damage{52,348,40,24},distant_bounds{52,348,2464,800};
    const Box screen{0,0,w,h};
    const auto ink=[&](Box bounds,unsigned color,bool preserve) {
        auto tile=std::make_shared<HeldCanvasInk>();
        tile->preserve_alpha=preserve;
        tile->content_key=color;
        auto d=At1VkTextureDescriptor{};
        d.size={bounds.w,bounds.h,1};d.format=At1VkTextureFormat_RGBA8Unorm;
        d.mipLevelCount=1;d.usage=At1VkTextureUsage_Sampled|At1VkTextureUsage_TransferDst;
        tile->texture=at1VkDeviceCreateTexture(g_device,&d);
        std::vector<unsigned> pixels(bounds.area());
        for (unsigned i=0;i<pixels.size();++i)pixels[i]=color+(i&63u);
        auto dst=At1VkImageSlice{};dst.texture=tile->texture;
        auto row=At1VkBufferPitch{};row.rowLength=bounds.w;row.imageHeight=bounds.h;
        at1VkUploadTexture(g_device,&dst,pixels.data(),pixels.size()*4,&row,&d.size);
        return tile;
    };
    const auto overlay=ink(screen,0x60311320,true);
    const auto raster=[&](OwnedScene &scene,std::array<float,4> rect,unsigned rgb,unsigned z,bool blend=false) {
        OwnedScene::RasterSetup setup{};
        setup[0]=blend ? 0xaa29u : 512u|2048u;
        setup[3]=PSMCT24;setup[6]=PSMZ16S;setup[23]=0xffffu;setup[32]=z;
        setup[7]=blend ? 0x44100u : 1u<<8;
        OwnedScene::Draw tile{};
        tile.destination=blend;
        tile.run.look.native_compose=blend;
        tile.run.look.zwrite=!blend;tile.run.look.mask=7;
        tile.run.shapes=1;tile.run.vertices=6;
        tile.run.scissor[2]=w;tile.run.scissor[3]=h;
        const auto v=[&](float x,float y) {
            return Vtx{x,y,z*depth_unit,float(rgb&255u),
                float(rgb>>8&255u),float(rgb>>16&255u),blend ? 64.f : 128.f,0,0,1,0,0};
        };
        const auto [left,top,right,bottom]=rect;
        const auto a=v(left,top),b=v(right,top),c=v(left,bottom),d=v(right,bottom);
        const std::array corners{a,b,c,b,d,c};
        scene.hold_draw(tile,setup.data(),corners);
    };
    const auto fill=[&](OwnedScene &scene,unsigned rgb,bool moved) {
        scene.device=g_device;scene.width=w;scene.height=h;
        scene.logical_w=logical_w;scene.logical_h=logical_h;
        scene.projection=1.f;scene.continuity=1;scene.clear={21,39,57,93};
        if (raw_screen) {
            constexpr std::array backdrop{0.f,0.f,640.f,360.f};
            if (distant) raster(scene,backdrop,0x001d7246u,17);
            const float x=moved ? (distant ? 607.f : 1.f) : 0.f;
            const float y=moved ? (distant ? 195.f : 1.f) : 0.f;
            raster(scene,{13.25f+x,87.25f+y,21.75f+x,91.75f+y},rgb,moved ? 149 : 101);
            if (distant) raster(scene,backdrop,0x00512d90u,0,true);
        } else {
            scene.actions.emplace_back(OwnedScene::Canvas{ink(patch,rgb,false),patch,
                {at1::native_ui::VisualProducer::dialogue,1,0}});
        }
        scene.actions.emplace_back(OwnedScene::Canvas{overlay,screen,
            {at1::native_ui::VisualProducer::dialogue,2,0}});
    };
    OwnedScene old,current;
    fill(old,0x80a43112,false);fill(current,0x80ca7551,true);
    auto window=make_gen(w,h,logical_w,logical_h);
    const auto target=::at1::vulkan_scene::VisualTarget::retain({1,w,h},1,window->color,window->depth,0xffffffu);
    // The full-size blend forces a real destination snapshot on the portable
    // route. Its samples should be copied only in the two repaired regions.
    const auto local=g_gpu.local_color_pl;
    if (distant) g_gpu.local_color_pl=nullptr;
    const auto paint=[&](OwnedScene &scene,const OwnedScene *prior) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(prior ? scene.record_over(*prior,1,encoder,*target) : scene.record_at(1,encoder,*target),
             "record overlapping translucent ink");
        auto &depth=*visual_target_planes(*target)->depth_owner;
        depth.ensure_integer(encoder,w,h,target->depth());
        auto result=read(encoder,target->color(),target->depth(),w,h,depth.integer);
        scene.recording_submitted(*target);
        return result;
    };
    const auto original=paint(old,nullptr);
    BattleGpuWork partial{},full{};
    battle_gpu_work=&partial;
    const auto repaired=paint(current,&old);
    const auto damage=current.changed_bounds(*target);
    battle_gpu_work=&full;
    const auto reference=paint(current,nullptr);
    battle_gpu_work=nullptr;
    g_gpu.local_color_pl=local;
    const auto expected=distant ? distant_bounds : raw_screen ? raster_damage : patch;
    need(same_planes(repaired,reference) &&
         repaired.color!=original.color,"clipped replay matches the full translucent stack on all planes");
    if (raw_screen) {
        const auto removed=350*w+54,covered=distant ? 1133*w+2483 : 360*w+64;
        need(original.exact[removed]==101 && repaired.exact[removed]==(distant ? 17u : 0u) && repaired.exact[covered]==149,
            "moving a raw Screen primitive removes old Z and writes new Z");
    }
    if (distant) {
        const auto gap=720*w+1280;
        need(repaired.color[gap]==original.color[gap] && repaired.exact[gap]==17 &&
            partial.rectangle_clears==2 && partial.copied_texels==1440 && full.copied_texels==w*h,
            "two sparse clears and feedback snapshots preserve the occupied gap on all planes");
        std::printf("Retained disjoint Screen snapshots %llu -> %llu texels\n",
            (unsigned long long)full.copied_texels,(unsigned long long)partial.copied_texels);
    }
    std::printf("Retained %s damage %llu -> %llu workgroups\n",distant ? "disjoint QHD Screen" : raw_screen ? "QHD Screen" : "canvas",
        (unsigned long long)full.workgroups,(unsigned long long)partial.workgroups);
    need(damage==std::array{expected.x,expected.y,expected.w,expected.h} &&
         partial.workgroups==(distant ? 30 : raw_screen ? 15 : 2) && full.workgroups==(raw_screen ? 57600 : 49),
         "ordered replay dispatches only the guarded rectangle under the full Canvas");
}

void retained_canvas_backdrop_pixels() {
    scene_reset(true);
    scene_extent(width,height,width,height);
    const auto state=gpu::state(0,PSMCT32,width,height);
    initialize_fixture_target(state);
    gpu::wait_idle();
    const auto pixels=std::make_shared<const std::vector<unsigned>>(width*height,0x00314159u);
    const auto restore=[&] {
        // Queue the clear before the RGB import in the same submission. The
        // clear creates its scene owner during encoding, AFTER upload admission.
        scene_position(0);
        auto &clear=push_op(LOp::Draw,SC.target().gen.get());
        clear.picture_layout=authored_scene::layout.load();
        clear.motion_clear={{9,17,25,93}};
        clear.surface_layout.color=clear.surface_layout.depth=true;
        measured_sprite_target=SC.target().gen->color;sprite_passes=0;
        gpu::upload_surface_pixels(fixture_color,width,height,pixels,false,{});
        gpu::wait_idle();
        measured_sprite_target=nullptr;
        return sprite_passes;
    };
    const auto ink=[&](bool publish=true,bool catalog=false) {
        at1::native_ui::Canvas label;
        label.x=3;label.y=4;label.width=label.height=8;
        label.visual_owner={at1::native_ui::VisualProducer::dialogue,7,0};
        constexpr std::uint32_t tint=0x65b18373u;
        const auto label_pixels=[&](std::uint32_t pixel) {
            if (catalog) {
                label.rgba.assign(64,pixel);
                label.retain_caption();
                label.tint=tint;
            } else {
                label.rgba.assign(64,at1::native_ui::tint_pixel(pixel,tint));
            }
        };
        label_pixels(0x804329abu);
        need(draw_native_ui(gpu::canvas_target(state.ctx[0]),label),"publish retained CT32 ink above a physical RGB backdrop");
        // A widget can legitimately emit two separately ordered regions with
        // the same producer/object/part identity. Neither may be dropped.
        label.x=width-11;
        label_pixels(0x8077a123u);
        need(draw_native_ui(gpu::canvas_target(state.ctx[0]),label),"publish second piece of the same canvas author");
        gpu::wait_idle();
        need(SC.target().gen->motion && SC.target().gen->motion->actions.size()==2,"both label pieces captured independently");
        if (publish) SC.target().gen->motion->publish_events(1);
    };
    const auto physical=[&](bool observe) {
        auto encoder=at1VkBeginEncoding(g_device);
        auto &g=*SC.target().gen;
        if (observe) materialize_visual_surface(encoder,g,true);
        return read_exact_planes(encoder,g);
    };
    need(restore()>0,"first physical backdrop materialization");
    const auto original=physical(false);
    need(original.color[width*height/2+width/2]==0x5d314159u && original.exact.front()==0 && original.depth.front()==0.f,
         "RGB import keeps the clear alpha and both depth planes");
    ink();
    const auto retained=physical(false);
    need(retained==original &&
         restore()==0,"only retained ink intervened, no framebuffer pass is needed");
    ink();
    const auto seen=physical(true);
    need(seen.color[5*width+4]!=original.color[5*width+4] &&
         seen.color[5*width+width-10]!=original.color[5*width+width-10] &&
         seen.exact==original.exact && seen.depth==original.depth,
         "a physical resource observation materializes both pieces without changing Z");
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const bool covered=y>=4 && y<12 && ((x>=3 && x<11) || (x>=width-11 && x<width-3));
        if (!covered)
            need(seen.color[y*width+x]==original.color[y*width+x],"untouched RGB backdrop survives canvas publication");
    }
    need(restore()>0,"the physical reader invalidates backdrop equivalence");
    const auto restored=physical(false);
    need(restored==original,
         "restore after an observed canvas reproduces all three planes");
    // Source readback can force the same held label before the display clock
    // publishes any history. Both routes must composite the captured ink.
    ink(false,true);
    const auto encoder=at1VkBeginEncoding(g_device);
    LOp select{};
    select.g=SC.target().gen.get();select.picture=42;select.picture_layout=authored_scene::layout.load();
    publish_visual_scene(select);
    auto frame=take_visual_scene(select.picture,select.picture_layout,17'000'000);
    need(frame && frame->fixed_sample_ns && !frame->source_pixels_current,
         "unpainted Canvas needs a source-time composition, not the physical bank");
    auto window=make_gen(width,height,width,height);
    const auto target=::at1::vulkan_scene::VisualTarget::retain(
        {select.picture_layout,width,height},window->id,window->color,window->depth,0xffffffu);
    need(target && frame->scene->record_at(*frame->fixed_sample_ns,encoder,*target),"sample discrete Canvas");
    auto &visual_depth=*visual_target_planes(*target)->depth_owner;
    visual_depth.ensure_integer(encoder,width,height,target->depth());
    const auto discrete=read(encoder,target->color(),target->depth(),width,height,visual_depth.integer);
    const auto unpublished=physical(true);
    const auto check=[&](const char *route,const Pixels &actual) {
        for(std::size_t i=0;i<seen.color.size();++i) {
            if(actual.color[i]==seen.color[i] && actual.exact[i]==seen.exact[i] && actual.depth[i]==seen.depth[i])continue;
            std::cerr<<"untimed Canvas "<<route<<" at "<<i%width<<','<<i/width
                     <<" RGBA 0x"<<std::hex<<actual.color[i]<<" expected 0x"<<seen.color[i]
                     <<" R32 0x"<<actual.exact[i]<<" expected 0x"<<seen.exact[i]
                     <<" D32 0x"<<std::bit_cast<unsigned>(actual.depth[i])
                     <<" expected 0x"<<std::bit_cast<unsigned>(seen.depth[i])<<std::dec<<'\n';
            need(false,"tinted catalog Canvas matches CPU-modulated ink and both depth planes");
        }
    };
    check("display",discrete);check("source",unpublished);
}

// Compare the single ordered shader to the two original material passes.
void qmap_triangle_depth() {
    if (!g_gpu.covered_field_module) return;
    constexpr unsigned z16=0x32u;
    Layer leaf;
    leaf.z=400;
    leaf.blend=Blend::over;leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=96;
    leaf.image=at1_tim2_transfer::kNativeSourceBit|0x514d5a57ull;
    leaf.texels={0x80684828u,0x20684828u,0x80684828u,0x00684828u};
    for (const auto [component,bits]:std::array{
             std::pair{0u,0x7fc00000u},std::pair{1u,0x7f800000u},std::pair{2u,1u}}) {
        auto mesh=*recipe(leaf,PSMCT24,400,z16).source.geometry;
        mesh.vertices[mesh.count-1].local[component]=std::bit_cast<float>(bits);
        WorldMeshPack packed(mesh);
        std::vector<std::uint32_t> words(packed.size());
        packed.pack(words);
        need(!packed.traits.finite_depth_positions,"unrepresentable neighbor uses the full projection");
    }
    enum class Chart { planar, sloped, tilted, crossing, behind, colored };
    for (auto chart:{Chart::planar,Chart::sloped,Chart::tilted,Chart::crossing,Chart::behind,Chart::colored}) {
        initialize(PSMCT24,width,height,z16);
        auto geometry=leaf;
        if (chart==Chart::sloped) geometry.dx=80;
        auto field=recipe(geometry,PSMCT24,400,z16);
        field.source.space=scene_source::WorldSpace::billboard;
        auto &projection=field.source.source.camera.projection;
        if (chart==Chart::colored) {
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*field.source.geometry);
            for (unsigned i=0;i<mesh->count;++i) mesh->vertices[i].rgba=0x40504020u+0x0c030405u*i;
            field.source.geometry=mesh;
            field.source.prim&=~8u;field.state.prim=field.source.prim;
            projection[3][0]=4.f;
        }
        if (chart==Chart::planar) projection[1][2]=-0.f;
        if (chart==Chart::tilted) projection[0][2]=2.f;
        if (chart==Chart::crossing) {
            projection[0][3]=.04f;projection[3][3]=-.4f;
            projection[0][0]=projection[1][1]=.3f;
        }
        if (chart==Chart::behind) projection[3][3]=-1.f;
        Layer blocker;
        blocker.x=26;blocker.w=10;blocker.z=420;blocker.color=0x80581448u;
        auto foreground=recipe(blocker,PSMCT24,401,z16);
        const auto draw=[&] {
            queue(foreground);queue(field);
            auto encoder=encode();
            return read_exact_planes(encoder,*SC.target().gen);
        };
        const auto passes=covered_field_passes;
        const auto candidate=draw();
        if (chart==Chart::planar)
            need(covered_field_passes>passes && candidate.depth[12*width+12]==leaf.z*depth_unit &&
                 candidate.depth[12*width+30]==blocker.z*depth_unit,
                 "planar field exercises ordered vertex depth and early occlusion");
        const auto shader=std::exchange(g_gpu.covered_field_module,nullptr);
        const auto reference=draw();
        g_gpu.covered_field_module=shader;
        need(same_planes(candidate,reference),
             "flat, sloped and camera-plane field triangles preserve RGBA, raw Z and D32 bits");
    }
}

void qmap_raster_depth() {
    qmap_triangle_depth();
    qmap_raster_depth_case(PSMCT24,width,height,true);
    qmap_raster_depth_case(PSMCT24,width,height);
    if (g_gpu.pc_dual_source) qmap_raster_depth_case(PSMCT32,width*5/4,height*5/4);
}

void textured_alpha_comparisons() {
    using A=AlphaTest;
    constexpr unsigned reference=64,fail_modes=4;
    constexpr std::array comparisons{A::never,A::always,A::less,A::at_most,A::equal,A::at_least,A::greater,A::not_equal};
    constexpr unsigned panel_w=width/fail_modes,panel_h=height/comparisons.size();
    constexpr std::array texels{
        ((reference-1)<<24)|0x002060a0u, (reference<<24)|0x0057822cu,
        ((reference+1)<<24)|0x00853064u, (128u<<24)|0x006e394eu};
    for (unsigned format:{PSMCT24,PSMCT32}) {
        std::vector<Layer> scene;
        for (unsigned row=0;row<comparisons.size();++row) for (unsigned fail=0;fail<fail_modes;++fail) {
            Layer tile;
            tile.x=fail*panel_w;tile.y=row*panel_h;tile.w=panel_w;tile.h=panel_h;tile.z=200;
            tile.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5700ull;
            tile.texels=texels;tile.reference=reference;tile.alpha_test=true;
            tile.alpha_fail=fail;tile.alpha_compare=comparisons[row];tile.blend=Blend::over;
            scene.push_back(tile);
            // Probe depth in both texel rows. Leave the first and last
            // raster rows visible for the same gate's color and alpha oracle.
            Layer behind;
            behind.x=tile.x;behind.y=tile.y+1;behind.w=tile.w;behind.h=tile.h-2;
            behind.z=tile.z-50;behind.color=0x9a6b2517u;
            scene.push_back(behind);
        }
        run(scene,format,"all authored alpha comparisons on mixed texture tiles");
    }
    std::puts("PASS PC textured coverage: every comparison and fail mode writes the authored channels and depth.");
}

void point_mask_pixels() {
    for (auto format:{PSMCT24,PSMCT32}) {
        std::vector<Layer> layers;
        const auto panel=[&](AlphaTest comparison,unsigned failure,unsigned failed_alpha) {
            Layer leaf;
            leaf.x=float(layers.size()/2)*10;leaf.y=0;leaf.w=10;leaf.h=height;
            leaf.z=200;leaf.blend=Blend::over;leaf.alpha_test=true;leaf.reference=96;
            leaf.alpha_compare=comparison;leaf.alpha_fail=failure;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|0x50434d6e10ull|unsigned(bool(failed_alpha));
            leaf.texels={(failed_alpha<<24)|0x254381,0x80715929,0x80176b65,0x004f3121};
            Layer behind;behind.x=leaf.x;behind.w=leaf.w;behind.y=4;behind.h=height-8;behind.z=150;
            layers.push_back(leaf);layers.push_back(behind);
        };
        for(auto failure:{0u,1u,3u})panel(AlphaTest::at_least,failure,0);
        panel(AlphaTest::equal,3,0);
        panel(AlphaTest::not_equal,3,0);
        run(layers,format,"point masks preserve RGB, stored alpha and depth",0);
        layers.clear();
        panel(AlphaTest::at_least,3,40);
        run(layers,format,"replacing a mask with partial ink keeps the failed RGB blend");
    }
    std::puts("PASS World point masks preserve RGB, alpha and depth.");
}

void mixed_screen_passes() {
    Run run{};
    run.look.two_pass=true;
    constexpr unsigned cells=1100;
    run.append_shapes(cells*6,6);
    run.append_shapes(3,3);
    run.append_shapes(12,6);
    unsigned calls=0,next=7;
    const RasterPipelines prepared{};
    record_split_shapes(run,run.look,next,[&](auto,const Look &,bool depth,unsigned first,unsigned count) {
        const auto expected=calls/2==cells ? 3u : 6u;
        need(first==next && count==expected && depth==bool(calls%2),
             "long line, triangle and quad preserve both passes at each source offset");
        if(depth)next+=expected;
        ++calls;
    },WorldPath::none,&prepared);
    need(calls==2*(cells+3) && next==7+cells*6+15,"mixed Screen passes cover the complete run");
}

void replacement_filter_pixels() {
    using Profile=at1::hd::ArtProfile;
    constexpr std::array profiles{Profile::original_filter,Profile::model,Profile::painted2d};
    constexpr std::array texels{0x80102040u,0x80f0c080u,0x80102040u,0x80f0c080u};
    initialize(PSMCT32);
    std::vector<Layer> expected;
    for(unsigned row=0;row<profiles.size();++row) {
        auto image=std::make_shared<at1::hd::Image>();
        image->width=image->height=2;image->format=4;image->art_profile=profiles[row];
        image->blocks=std::vector<std::uint32_t>(texels.begin(),texels.end());
        for(bool min_linear:{false,true})for(bool minify:{false,true}) {
            Layer tile;
            tile.x=(2*min_linear+minify)*16;tile.y=row*16;tile.w=tile.h=16;
            tile.image=at1_tim2_transfer::kNativeSourceBit|0x50434d5801ull;
            tile.texels.fill(0x80808080u); // A missed replacement cannot match the oracle.
            auto item=recipe(tile,PSMCT32,0x5800u+unsigned(expected.size()));
            // MXL=0, opposite MMAG/MMIN. Fixed LOD 0 selects MMAG and +1 selects MMIN.
            item.state.ctx[0].tex1=1ull|(min_linear ? 1ull<<6 : 1ull<<5)|(minify ? 16ull<<32 : 0ull);
            auto draw=queue(item)->source;
            draw.object.instance+=0x100000;
            draw.replacement=gpu::hd_replacement(image,0,0,2,2);
            scene_world_draw(std::move(draw));
            tile.texels=texels;
            tile.linear=profiles[row]!=Profile::painted2d && (minify ? min_linear : !min_linear);
            expected.push_back(tile);
        }
    }
    const auto encoder=encode();
    oracle(read(encoder,SC.target().gen->color,SC.target().gen->depth),expected,PSMCT32,
        "HD level-zero MMAG/MMIN and painted2d override");
}

void pixels() {
    replacement_filter_pixels();
    mixed_screen_passes();
    for(unsigned format:{PSMCT24,PSMCT32}) {
        // Each blend recipe occupies independent pixels in one target.
        // Share GPU initialization while retaining the same opacity cases.
        constexpr unsigned cell_w=8,cell_h=8,columns=width/cell_w;
        std::vector<Layer> blends;
        const auto add_blend=[&](Blend equation,unsigned rgb,unsigned alpha) {
            Layer tile;
            tile.x=(blends.size()%columns)*cell_w;tile.y=(blends.size()/columns)*cell_h;
            tile.w=cell_w;tile.h=cell_h;tile.color=(alpha<<24)|rgb;tile.blend=equation;
            blends.push_back(tile);
        };
        for(unsigned alpha:{0u,1u,16u,63u,64u,127u,128u,192u,255u})
            add_blend(Blend::over,0x00a16b35u,alpha);
        for(auto blend:{Blend::add,Blend::reverse,Blend::reverse_over,Blend::difference})
            for(unsigned alpha:{32u,64u,127u,128u})
                add_blend(blend,0x00312573u,alpha);
        need(blends.size()<=columns*(height/cell_h),"blend fixture cells fit the render target");
        run(blends,format,"independent opacity and authored blend equations");
        for(unsigned fail:{0u,1u,2u,3u}) {
            Layer leaf;leaf.z=200;leaf.blend=Blend::over;leaf.alpha_test=true;leaf.alpha_fail=fail;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d1000ull+fail);
            leaf.texels={0x802060a0u,0x202060a0u,0x802060a0u,0x202060a0u};
            Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
            run({leaf,behind},format,fail==0?"cutout":fail==1?"FB_ONLY core/fringe":fail==2?"ZB_ONLY core/fringe":"RGB_ONLY core/fringe");
        }
        for (bool linear:{false,true}) {
            Layer leaf;leaf.z=200;leaf.blend=Blend::over;
            leaf.alpha_test=true;leaf.alpha_fail=1;leaf.reference=64;leaf.linear=linear;
            leaf.image=at1_tim2_transfer::kNativeSourceBit|(0x50434d1080ull+unsigned(linear));
            leaf.texels={0x802060a0u,0x002060a0u,0x002060a0u,0x802060a0u};
            Layer behind;behind.y=24;behind.h=20;behind.z=150;behind.color=0x806b2517u;
            run({leaf,behind},format,linear ? "filtered binary opacity retains its FB_ONLY fringe" :
                                             "binary point opacity preserves rejected color and depth");
        }
        // Port the zero-alpha depth hazard from the ordered-field experiment.
        // RGB source-over is a no-op, but passing alpha=0 still writes Z.
        // An FB_ONLY alpha failure at the same Z must leave the later layer visible.
        Layer transparent;transparent.z=200;transparent.color=0x00482571u;
        transparent.blend=Blend::over;transparent.alpha_test=true;
        Layer later;later.y=24;later.h=20;later.z=150;later.color=0x806b2517u;
        transparent.reference=0;
        run({transparent,later},format,"zero-alpha pass still occludes later color");
        transparent.reference=1;transparent.alpha_fail=1;
        run({transparent,later},format,"zero-alpha FB_ONLY failure preserves earlier depth");
        Layer rising;rising.z=100;rising.dx=96;rising.color=0x804836c0u;
        Layer falling= rising;falling.z=196;falling.dx=-96;falling.color=0x80b07623u;
        run({rising,falling},format,"crossing depth meshes");
        Layer tied=falling;tied.compare=3;tied.color=0x8000ffffu;
        run({falling,tied},format,"strict depth rejects equal mesh");
        std::vector<Layer> accumulation;
        for(unsigned i=0;i<8;++i) {
            Layer layer;layer.z=100+i;layer.color=(64u<<24)|(0x00583320u+i*0x00050307u);layer.blend=Blend::over;
            accumulation.push_back(layer);
        }
        run(accumulation,format,"eight transparent layers",8);
    }
    point_mask_pixels();
    overlapping_coverage_pixels();
    disjoint_model_coverage_pixels();
    interlock_map_span_pixels();
    additive_depth_only_rejection();
    atlas_framebuffer_only_coverage();
    textured_alpha_comparisons();
    model_pixels();
    indexed_minification_pixels();
    for (const auto extent:{std::array{2u,2u},std::array{0u,4u},std::array{4u,0u}})
        uniform_repeat_feedback_pixels(extent[0],extent[1]);
    for (auto depth:{PSMZ16,PSMZ24,PSMZ32}) repeat_modulate_pixels(depth);
    opaque_repeat_over_snapshot();
    unlit_depth_bound_pixels();
    prepared_depth_bound_pixels();
    stock_model_address_pixels();
    stock_model_address_pixels(true);
    model_cutout_edges();
    std::puts("PASS PC materials: CT24/CT32 blends, cutouts, zero-alpha depth, crossing depths and accumulated layers.");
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
        auto &target=*SC.target().gen;
        // A real integer consumer requests export after all native draws;
        // it must observe the same ordered depth as the D32 attachment.
        oracle(read_exact_planes(encoder,target),layers,format,
               "Z16/Z16S native ordered depth, R32 export and zero alpha",1,0,true);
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
    constexpr unsigned opacity=64;
    constexpr std::array source_rgb{255u,230u,60u},gain{201u,177u,150u};
    const auto pack=[](const auto &rgb,unsigned alpha) {
        return rgb[0]|(rgb[1]<<8)|(rgb[2]<<16)|(alpha<<24);
    };
    for(unsigned format:{PSMCT24,PSMCT32})for(auto blend:{Blend::over,Blend::add,Blend::reverse,Blend::reverse_over,Blend::difference}) {
        initialize(format);
        Layer layer;layer.color=pack(source_rgb,opacity);layer.blend=blend;
        auto item=recipe(layer,format,0x5001);
        item.source.tint=pack(gain,128);
        queue(item);
        const auto backdrop=(blend==Blend::reverse || blend==Blend::difference) ? 255u : 0u;
        const std::array clear_rgb{backdrop,backdrop,backdrop};
        const auto background_color=pack(clear_rgb,0);
        const auto encoder=encode(true,background_color);
        const auto actual=read(encoder,SC.target().gen->color,SC.target().gen->depth);
        std::array<unsigned,3> blended{};
        for (unsigned channel=0;channel<3;++channel) {
            const auto extended=source_rgb[channel]*gain[channel]/128;
            blended[channel]=compose_component(extended,backdrop,opacity,blend);
        }
        const auto covered=pack(blended,format==PSMCT24 ? 0u : opacity);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const bool inside=x+.5f>=layer.x && x+.5f<layer.x+layer.w &&
                y+.5f>=layer.y && y+.5f<layer.y+layer.h;
            const auto expected=inside?covered:background_color;
            const auto at=y*width+x;
            for(unsigned channel=0;channel<4;++channel) {
                const auto a=int((actual.color[at]>>(8*channel))&255u),b=int((expected>>(8*channel))&255u);
                if(unsigned(std::abs(a-b))>(inside && channel!=3 ? 1u : 0u)) {
                    std::cerr<<"extended source RGB: format="<<format<<" blend="<<unsigned(blend)
                        <<" pixel="<<x<<','<<y<<" got="<<std::hex<<actual.color[at]<<" expected="<<expected<<std::dec<<'\n';
                    throw std::runtime_error("PC blend clamped extended source RGB before applying its weight");
                }
            }
            need(actual.depth[at]==(inside ? layer.z*depth_unit : 0.f),
                 "extended source RGB retains attachment depth");
        }
    }
    std::puts("PASS PC materials: untextured gains above one preserve authored blend equations and depth.");
}

void screen_prefix(unsigned format,unsigned color,unsigned z) {
    auto screen=gpu::state(0,format,width,height);
    auto &raster=screen.ctx[0];
    raster.zbuf=std::uint64_t(PSMZ24&15u)<<24;
    raster.test=(1u<<16)|(1u<<17); // always pass depth
    auto vertices=gpu::make_sprite({0,0,width,height},color);
    for(auto &vertex:vertices) {
        vertex.a=color>>24;
        vertex.z=z;
    }
    gpu::queue_state(screen,vertices,0);
}

void texture_motion() {
    using namespace live;
    initialize(PSMCT32);
    Layer layer;layer.x=8;layer.w=16;layer.y=8;layer.h=24;layer.z=120;layer.blend=Blend::over;
    layer.image=at1_tim2_transfer::kNativeSourceBit|0x50434d2000ull;layer.texels.fill(0x40735129u);
    layer.alpha_test=true;layer.alpha_fail=2;layer.reference=64;
    auto recipe0=recipe(layer,PSMCT32,0x3001);
    const auto left=queue(recipe0);auto encoded=encode();
    auto first=read(encoded,SC.target().gen->color,SC.target().gen->depth);oracle(first,std::span(&layer,1),PSMCT32,"original texture");
    recipe0.source.frame=2;recipe0.source.source.camera.sample=2;
    auto &camera=recipe0.source.source.camera;
    camera.eye={-12,0,0,1};camera.view=scene_camera::view_from_pose(camera.axes,camera.eye,camera.bias_zoom);
    const auto right=queue(recipe0);encoded=encode();
    const auto right_pixels=read(encoded,SC.target().gen->color,SC.target().gen->depth);
    oracle(right_pixels,std::span(&layer,1),PSMCT32,"camera endpoint",1,12);
    auto staging=make_gen(width,height,width,height);
    LOp opening{};opening.picture_layout=0x50434d;opening.motion_clear=std::array<std::uint8_t,4>{
        background&255u,(background>>8)&255u,(background>>16)&255u,background>>24};
    motion_begin_native(*staging,opening);
    auto &frame=*staging->motion;frame.picture=1;
    frame.actions={OwnedScene::World{left}};
    auto next=frame;next.picture=2;next.actions={OwnedScene::World{right}};
    const auto output=::at1::vulkan_scene::VisualTarget::retain({0x50434d,width,height},0x50434d,
        staging->color,staging->depth,0xffffffu);
    need(bool(output),"retain PC material motion target");
    const auto sample=[&](VisualFixturePhase phase) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(fixture_record(frame,next,phase,encoder,*output),"sample the authored PC material camera channel");
        return read(encoder,output->color(),output->depth());
    };
    const auto midpoint=sample({1,2});oracle(midpoint,std::span(&layer,1),PSMCT32,"camera midpoint",1,6);
    oracle(sample({1,4}),std::span(&layer,1),PSMCT32,"camera quarter",1,3);

    // The image, material setup and pose stay fixed. The new tint crosses
    // AREF, writing depth while preserving every channel of the clear color.
    const auto tint=recipe0.source.tint;
    recipe0.source.tint=(tint&0x00ffffffu)|0x40000000u;
    ++recipe0.source.frame;++camera.sample;
    queue(recipe0);encoded=encode();
    const auto depth_only=read(encoded,SC.target().gen->color,SC.target().gen->depth);
    need(std::ranges::all_of(depth_only.color,[](unsigned color) { return color==background; }) &&
         same_d32(depth_only,right_pixels),"new opacity preserves clear RGBA and writes exact endpoint Z");
    const auto retained=sample({1,2});
    need(retained.color==midpoint.color && same_d32(retained,midpoint),
         "same-image opacity change preserves retained RGBA and D32 bit for bit");
    recipe0.source.tint=tint;

    Layer changed=layer;changed.texels.fill(0x40672517u);publish(changed);
    ++recipe0.source.frame;++camera.sample;
    queue(recipe0);encoded=encode();
    oracle(read(encoded,SC.target().gen->color,SC.target().gen->depth),std::span(&changed,1),PSMCT32,"replacement image",1,12);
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
    const auto endpoint=[&] {
        screen_prefix(PSMCT32,background,0);
        const auto node=queue(stationary);
        const auto selected=scene_picture({fixture_color,width,height,stationary.source.frame},true);
        need(selected.width==width && selected.height==height,"select the atlas source endpoint");
        auto texture=scene_seal_texture();
        need(bool(texture),"retain the atlas source endpoint");
        auto pixels=read(encode(false),texture.color,SC.target().gen->depth);
        return std::tuple{node,std::move(texture),std::move(pixels)};
    };
    const auto [original,original_texture,original_pixels]=endpoint();
    oracle(original_pixels,std::span(&atlas,1),PSMCT32,"original stationary atlas phase",0);

    const auto original_geometry=stationary.source.geometry;
    auto phase=std::make_shared<scene_source::WorldGeometry>(*original_geometry);
    ++phase->revision;
    for (auto &vertex:std::span(phase->vertices).first(phase->count)) vertex.uv[0]+=.5f;
    stationary.source.geometry=std::move(phase);
    ++stationary.source.frame;
    const auto [advanced,advanced_texture,advanced_pixels]=endpoint();
    auto advanced_atlas=atlas;
    advanced_atlas.texels[0]=atlas.texels[1];advanced_atlas.texels[2]=atlas.texels[3];
    oracle(advanced_pixels,std::span(&advanced_atlas,1),PSMCT32,"advanced stationary atlas phase",0);
    need(advanced_pixels.color!=original_pixels.color && advanced_pixels.depth==original_pixels.depth,
         "switching a stationary atlas phase changes RGBA and preserves depth");

    auto after=frame;after.actions={OwnedScene::World{advanced}};

    // Translate the instance by four pixels as its UVs return to the original
    // phase. Interior poses keep the advanced UVs while the placement moves.
    constexpr float travel=-4.f;
    auto returned_phase=std::make_shared<scene_source::WorldGeometry>(*original_geometry);
    returned_phase->revision+=2;
    stationary.source.geometry=std::move(returned_phase);
    stationary.source.model[3][0]=travel;
    ++stationary.source.frame;
    const auto [returned,returned_texture,returned_pixels]=endpoint();
    oracle(returned_pixels,std::span(&atlas,1),PSMCT32,"original atlas phase at the moved endpoint",0,travel);
    auto moved=after;++moved.picture;moved.actions={OwnedScene::World{returned}};

    auto replacement=atlas;
    replacement.texels.fill(0x80751943u);
    publish(replacement);
    ++stationary.source.frame;
    screen_prefix(PSMCT32,background,0);
    queue(stationary);
    oracle(read(encode(false),SC.target().gen->color,SC.target().gen->depth),std::span(&replacement,1),
           PSMCT32,"replacement atlas at the moved endpoint",0,travel);

    for(const auto weight:{VisualFixturePhase{1,2},{3,4}}) {
        const auto encoder=at1VkBeginEncoding(g_device);
        need(fixture_record(after,moved,weight,encoder,*output),"record moving atlas sample");
        const auto pixels=read(encoder,output->color(),output->depth());
        oracle(pixels,std::span(&advanced_atlas,1),PSMCT32,"moving sample keeps the left atlas phase",
               0,travel*float(weight.alpha()));
    }
    const auto verify_source=[&](const SceneTexture &texture,const Pixels &expected) {
        const auto pixels=read(at1VkBeginEncoding(g_device),texture.color,output->depth());
        need(pixels.color==expected.color,"new atlas publication changed retained original RGBA");
    };
    verify_source(original_texture,original_pixels);
    verify_source(advanced_texture,advanced_pixels);
    verify_source(returned_texture,returned_pixels);
    std::cout<<"PASS Qmap atlas phases: exact stationary and moving RGBA/Z, held interior phase and retained originals.\n";
    std::cout<<"PASS PC materials: camera endpoints/quarter/midpoint, immutable image replacement and retained interpolation resource lifetime.\n";
}

void field_bounds_bench() {
    WorldInstance node;
    auto mesh=std::make_shared<WorldMesh>();
    node.mesh=mesh;
    node.scissor={0,0,2560,1440};
    mesh->bounds={scene_source::Vector{0,0,0,1},scene_source::Vector{28,32,0,1}};
    WorldUniform pose{};
    pose.model=pose.billboard=identity;
    pose.rect={640,448,1440,1};pose.parameters[1]=2560;
    scene_source::Camera camera{};
    camera.view=camera.projection=identity;
    for(unsigned frame=0;frame<108;++frame) {
        const auto start=std::chrono::steady_clock::now();
        const auto cpu=std::clock();
        unsigned visible=0,expected=0;
        for(unsigned i=0;i<1024;++i) {
            const bool outside=i%5==0;
            pose.billboard[3][0]=outside ? -150.f : float((i*17+frame)%590);
            pose.billboard[3][1]=float((i*41+frame)%400);
            visible+=world_sample_bounds(node,pose,camera,raster::BoundsUse::visibility_test).area()!=0;
            expected+=!outside;
        }
        const auto elapsed_cpu=std::clock()-cpu;
        const auto wall=std::chrono::steady_clock::now()-start;
        need(visible==expected,"field visibility changed at a sampled pose");
        if(frame>=8)std::printf("BOUNDS wall_us=%.3f process_cpu_us=%.3f visible=%u\n",
            std::chrono::duration<double,std::micro>(wall).count(),elapsed_cpu*1.e6/CLOCKS_PER_SEC,visible);
    }
}

// A held HiP layer can be fully faded while an overlapping layer still
// paints. Alternate visibility at publication to exercise material proof reuse.
void hip_fade_bench(bool held_prefix=false,bool visual=false,bool faded_prefix=false,bool sampled_models=false) {
    struct HeldAnimation final : scene_source::WorldAnimation {
        bool sample(std::int64_t,unsigned,scene_source::Matrix &world,scene_source::Matrix &normal) const override {
            world=normal=identity;return true;
        }
    };
    initialize(PSMCT24,512,384,0x3au);
    const auto animation=sampled_models ? std::make_shared<HeldAnimation>() : nullptr;
    auto program=std::make_shared<scene_source::WorldModelState>();
    program->program=7;program->normal=program->camera=identity;program->clip={0,0,0,1000};
    const auto clipped=std::make_shared<scene_source::WorldModelState>(*program);
    clipped->clip[3]=0.f;
    std::vector<Recipe> actors;
    for(unsigned i=0;i<128;++i) {
        Layer layer;
        layer.x=float(i%16)*3.5f+1;layer.y=float(i/16)*4.5f+1;
        layer.w=9;layer.h=8;layer.z=100+i;
        layer.blend=Blend::over;layer.alpha_test=true;layer.alpha_fail=1;layer.reference=64;
        layer.image=at1_tim2_transfer::kNativeSourceBit|0x3000|(i/8);
        layer.texels.fill(0x80684828u+(i/8)*0x10203u);
        auto item=recipe(layer,PSMCT24,i+1,0x3au);
        auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        for(auto &v:geometry->vertices)v.extra={128,128,128,128};
        item.source.resource|=1ull<<63;
        item.source.geometry=geometry;item.source.program=program;item.source.animation=animation;
        actors.push_back(std::move(item));
    }
    const auto display=visual ? make_gen(512,384,width,height) : nullptr;
    const auto target=visual ? ::at1::vulkan_scene::VisualTarget::retain({authored_scene::layout.load(),512,384},display->id,
        display->color,display->depth,0xffffffu) : nullptr;
    if (visual) need(bool(target),"retain independent HiP target");
    for(unsigned frame=1;frame<=40;++frame) {
        const auto cpu=std::clock();
        const auto start=std::chrono::steady_clock::now();
        measure_world=frame==8;
        if(measure_world) {
            world_raster_draws=world_compute_dispatches=world_passes=0;
            rgba_z_copy_bytes=0;
        }
        if (held_prefix)actors.front().source.program=frame==24 ? clipped : program;
        for(unsigned i=0;i<actors.size();++i) {
            auto &item=actors[i];
            item.source.frame=frame;
            // A held room model can precede the moving character sections.
            const auto phase=held_prefix && i+8<actors.size() ? 0u : frame;
            item.source.tint=(i+phase)%4==0 && !(faded_prefix && i+8<actors.size()) ? 0x80808080u : 0x00808080u;
            queue(item);
        }
        if (visual) {
            submit(encode(true,background,false));
            const auto scene=take_world_capture(frame);
            if (frame==2) {
                const auto abandoned=at1VkBeginEncoding(g_device);
                need(scene->record_at(0,abandoned,*target),"record provisional HiP prefix");
                at1VkEncoderRelease(abandoned);
            }
            const auto encoder=at1VkBeginEncoding(g_device);
            need(scene->record_at(0,encoder,*target),"record independent HiP scene");
            submit(encoder);
            scene->recording_submitted(*target);
        } else submit(encode());
        fence();measure_world=false;
        const auto end=std::chrono::steady_clock::now();
        const auto elapsed_cpu=std::clock()-cpu;
        if (held_prefix && frame>=23 && frame<=25) {
            const auto &rendered=visual ? *display : *SC.target().gen;
            const auto probe=read(at1VkBeginEncoding(g_device),rendered.color,rendered.depth,512,384);
            const unsigned offset=12*512+12;
            // This pixel belongs only to the opening model. Its shader clip
            // changes at tick 24 and restores the original mesh at tick 25.
            const bool hidden=frame==24 || faded_prefix;
            const auto expected=hidden ? background : (background&0xff000000u)|(actors.front().layer.texels[0]&0xffffffu);
            need(probe.color[offset]==expected &&
                 probe.depth[offset]==(hidden ? 0.f : actors.front().layer.z*depth_unit),
                 "model program transition must change both visual attachments at its source tick");
        }
        if(frame==8 && faded_prefix)
            need(world_raster_draws>0 && rgba_z_copy_bytes==0,"a faded leading model must not add attachment restores");
        if(frame==8)
            std::printf("HIP_COUNTS draws=%u passes=%u dispatches=%u rgba_z_copy_bytes=%llu\n",
                world_raster_draws,world_passes,world_compute_dispatches,
                (unsigned long long)rgba_z_copy_bytes);
        if(frame>8)
            std::printf("HIP wall_ms=%.6f cpu_ms=%.6f\n",
                std::chrono::duration<double,std::milli>(end-start).count(),elapsed_cpu*1000./CLOCKS_PER_SEC);
    }
    const auto &rendered=visual ? *display : *SC.target().gen;
    const auto output=read(at1VkBeginEncoding(g_device),rendered.color,rendered.depth,512,384);
    for(unsigned y=0;y<384;++y)for(unsigned x=0;x<512;++x) {
        unsigned color=background;
        float z=0;
        for(unsigned i=0;i<actors.size();i+=4) {
            if(faded_prefix && i+8<actors.size())continue;
            const auto &layer=actors[i].layer;
            const auto sx=(x+.5f)/8,sy=(y+.5f)/8;
            if(sx>=layer.x && sx<layer.x+layer.w && sy>=layer.y && sy<layer.y+layer.h) {
                color=(background&0xff000000u)|(layer.texels[0]&0xffffffu);
                z=layer.z*depth_unit;
            }
        }
        need(output.color[y*512+x]==color && output.depth[y*512+x]==z,"HiP fade color/depth mismatch");
    }
    std::puts("HIP_PIXELS exact color and D32 for all 128 layers");
}

void field_coverage_bench(bool moving_tail=false,bool moving_masks=false) {
    initialize(PSMCT24,512,384);
    std::vector<Recipe> field;
    for (unsigned i=0;i<256;++i) {
        Layer leaf;
        leaf.x=float(i%16)*3.5f;leaf.y=float(i/16)*2.5f;
        leaf.w=7;leaf.h=6;leaf.z=100+i;
        leaf.image=at1_tim2_transfer::kNativeSourceBit|0x1000|(i/16);
        leaf.linear=true;leaf.blend=Blend::over;leaf.alpha_test=true;leaf.alpha_fail=1;
        leaf.reference=(i%4==0) ? 96 : 1;
        const auto rgb=0x00402018u+(i/16)*0x020101u;
        leaf.texels={rgb,0x80000000u|rgb,rgb,0x40000000u|rgb};
        if(moving_masks) {
            leaf.linear=false;
            leaf.reference=96;
            leaf.texels[3]=0x80000000u|rgb;
        }
        field.push_back(recipe(leaf,PSMCT24,0x4000+i));
    }
    for(unsigned frame=1;frame<=41;++frame) {
        const auto cpu=std::clock();
        auto start=std::chrono::steady_clock::now();
        measure_world=frame==8;
        if(measure_world) {
            world_raster_draws=world_compute_dispatches=world_passes=0;
            world_color_copy_bytes=world_depth_copy_bytes=0;
        }
        if(moving_masks)
            for(auto &item:field)item.source.model[3][0]=frame%2 ? -.25f : .25f;
        if(moving_tail)field.back().source.model[3][0]=frame%2 ? -4.f : 4.f;
        for(auto &item:field) {item.source.frame=frame;queue(item);}
        submit(encode());fence();
        auto end=std::chrono::steady_clock::now();
        const auto elapsed_cpu=std::clock()-cpu;
        measure_world=false;
        if(frame==8)
            std::printf("FIELD_COUNTS draws=%u passes=%u dispatches=%u copy_bytes=%llu\n",
                world_raster_draws,world_passes,world_compute_dispatches,
                (unsigned long long)(world_color_copy_bytes+world_depth_copy_bytes));
        if(frame>8 && frame<41)
            std::printf("FIELD wall_ms=%.6f cpu_ms=%.6f submit=%llu\n",
                std::chrono::duration<double,std::milli>(end-start).count(),elapsed_cpu*1000./CLOCKS_PER_SEC,
                static_cast<unsigned long long>(last_submission));
    }
    auto output=read(at1VkBeginEncoding(g_device),SC.target().gen->color,SC.target().gen->depth,512,384);
    const auto hash=[](const auto &plane) {
        std::uint64_t value=14695981039346656037ull;
        for(auto byte:std::as_bytes(std::span(plane)))value=(value^std::to_integer<unsigned>(byte))*1099511628211ull;
        return (unsigned long long)value;
    };
    need(!std::ranges::all_of(output.color,[&](auto c){return c==background;}) &&
         std::ranges::any_of(output.depth,[](float z){return z>0;}),"field must draw color and depth");
    std::printf("FIELD_PIXELS color=%016llx depth=%016llx\n",hash(output.color),hash(output.depth));
    at1VkFinishQueueTiming(g_device);
}

void interlock_depth_publication_pixels() {
    auto &sync=native_depth_sync;
    initialize(PSMCT24,width,height,PSMZ16);
    need(sync.prepare_interlock(),"prepare depth publication without requiring fragment interlock");
    constexpr std::array<unsigned,4> pattern{0,1,32767,65535};
    seed_fixture_planes([&](unsigned x,unsigned y) {
        return PlaneSeed{background,pattern[x%pattern.size()],123.25f+float(y)};
    });
    const auto surface=scene_read_surface(fixture_color);
    need(surface && surface.integer,"retain imported raw and raster depth for publication test");
    NativeDepthSync::CachedGroup cache;
    constexpr scene_snapshot_batch::Rect first{11,7,19,17},second{20,15,31,19};
    // Restoring a surface does not select it as the current draw target.
    // Encode the read queued above, then publish against retained views.
    hw::scene_prepare();
    auto encoder=at1VkBeginEncoding(g_device);
    hw::scene_encode(encoder,~0u);
    sync.sync_raster_depth(encoder,surface.integer,surface.depth,first,cache);
    const auto published=read(encoder,surface.color.color,surface.depth,width,height,surface.integer);
    const auto contains=[](auto box,unsigned x,unsigned y) {
        return x>=box.x && x<box.x+box.w && y>=box.y && y<box.y+box.h;
    };
    const auto check=[&](const Pixels &pixels,bool switched) {
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto at=y*width+x;
            const auto raw=pattern[x%pattern.size()];
            const float expected=switched && contains(second,x,y) ? 65535.f :
                contains(first,x,y) ? float(raw) : 123.25f+float(y);
            need(pixels.color[at]==background && pixels.exact[at]==raw && pixels.depth[at]==expected*depth_unit,
                "bounded publication changes only D32 inside its rectangle and preserves raw Z and fractional surroundings");
        }
    };
    check(published,false);
    auto desc=At1VkTextureDescriptor{};
    desc.size={width,height,1};desc.format=At1VkTextureFormat_R32Uint;
    desc.usage=At1VkTextureUsage_Sampled|At1VkTextureUsage_ColorAttachment;
    using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
    Texture replacement(at1VkDeviceCreateTexture(g_device,&desc),at1VkTextureRelease);
    need(bool(replacement),"allocate replacement publication source");
    encoder=at1VkBeginEncoding(g_device);
    auto attachment=At1VkRenderPassColorAttachment{};
    attachment.view=replacement.get();attachment.clearValue.uint32[0]=65535;
    attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
    auto pass_desc=At1VkRenderPassDescriptor{};
    pass_desc.colorAttachmentCount=1;pass_desc.colorAttachments=&attachment;
    const auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);
    need(pass,"clear replacement raw depth");at1VkRenderPassEnd(pass);
    sync.sync_raster_depth(encoder,replacement.get(),surface.depth,second,cache);
    sync.sync_raster_depth(encoder,replacement.get(),surface.depth,{},cache);
    const auto prior=read(encoder,surface.color.color,surface.depth,width,height,surface.integer);
    check(prior,true);
    constexpr std::array<scene_snapshot_batch::Rect,3> regions{{{2,2,4,3},{},{57,39,4,3}}};
    encoder=at1VkBeginEncoding(g_device);
    sync.sync_raster_depth_regions(encoder,replacement.get(),surface.depth,regions,cache);
    sync.sync_raster_depth_regions(encoder,replacement.get(),surface.depth,{},cache);
    const auto sparse=read(encoder,surface.color.color,surface.depth,width,height,surface.integer);
    need(sparse.color==prior.color && sparse.exact==prior.exact,"sparse depth publication preserves color and R32");
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto at=y*width+x;
        const auto expected=contains(regions[0],x,y) || contains(regions[2],x,y) ?
            65535.f*depth_unit : prior.depth[at];
        need(sparse.depth[at]==expected,"sparse publication preserves every gap, including fractional depth");
    }
    std::puts("PASS sparse interlock depth publication: disjoint regions, empty inputs and unchanged fractional gaps.");
    std::puts("PASS interlock depth publication: bounded raw-to-D32, exact zero/max Z16, fractional surroundings, source replacement and empty region.");
}

void field_feedback_extrapolated_pixels() {
    struct LayerValue { unsigned color,z; int dx,dy; };
    constexpr LayerValue layers[]{
        {0xc12525e0u,400,0,0}, {0x3fca0473u,450,6,2},
        {0x400082e7u,425,-3,8}, {0xb4ffff00u,424,7,-2},
        {0xd304d020u,425,4,0}, {0x000b91cdu,426,-1,-3},
    };
    const std::array saved{g_gpu.field_feedback_ordered,g_gpu.field_feedback_stock};
    for (const unsigned format:{PSMCT24,PSMCT32}) for (const unsigned zfmt:{PSMZ16,PSMZ16S})
    for (const bool fractional:{false,true}) {
        const auto run=[&](bool enabled,bool stock=true) {
            initialize(format,width,height,zfmt);
            g_gpu.field_feedback_ordered=enabled ? saved[0] : nullptr;
            g_gpu.field_feedback_stock=enabled && stock ? saved[1] : nullptr;
            if (fractional) {
                seed_fixture_planes([](unsigned x,unsigned) {
                    const float prior=400.f+(x<width/2 ? .5f : -.5f);
                    return PlaneSeed{background,unsigned(prior),prior};
                });
            }
            Layer effect;effect.blend=Blend::over;effect.alpha_test=true;effect.alpha_fail=1;effect.reference=64;
            auto item=recipe(effect,format,0x6840,zfmt);
            auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            const auto corner=mesh->vertices;
            mesh->count=3*std::size(layers);mesh->vertices.resize(mesh->count);
            for(unsigned n=0;n<std::size(layers);++n) for(unsigned i=0;i<3;++i) {
                auto &vertex=mesh->vertices[3*n+i];vertex=corner[i];
                vertex.local[0]+=layers[n].dx;vertex.local[1]+=layers[n].dy;
                vertex.local[2]=float(layers[n].z);vertex.rgba=layers[n].color;
            }
            item.source.geometry=std::move(mesh);queue(item);
            // This ordinary attachment draw must observe depth published by
            // the preceding storage interlock run in the same submission.
            Layer observer;observer.x=28;observer.y=8;observer.w=24;observer.h=20;
            observer.z=425;observer.color=0x80e21b56u;
            auto next=recipe(observer,format,0x6841,zfmt);queue(next);
            drew_field_full_feedback=false;measure_world=true;
            const auto encoder=encode(!fractional);measure_world=false;
            const auto pixels=read_exact_planes(encoder,*SC.target().gen);
            need(drew_field_full_feedback==(enabled && saved[0] && !fractional),
                 "Field ordered feedback requires paired integer/D32 depth and an eligible pipeline");
            return pixels;
        };
        const auto reference=run(false),ordered=run(true);
        need(ordered==reference,"Field FB_ONLY ordered feedback preserves every RGBA8/R32/D32 bit");
        if (saved[1] && !fractional)
            need(run(true,false)==ordered,"general and stock Field feedback agree");
        for (int y=0;y<int(height);++y) for (int x=0;x<int(width);++x) {
            unsigned rgba=background;
            float z=fractional ? 400.f+(x<int(width/2) ? .5f : -.5f) : 0.f;
            unsigned raw=unsigned(z);
            for(const auto layer:layers) {
                const int u=2*(x-8-layer.dx)+1,v=2*(y-4-layer.dy)+1;
                // This material's fallback compares the authored integer Z.
                // D32 remains independently fractional on alpha failure.
                if(u<0 || v<0 || 40*u+48*v>=2*48*40 || layer.z<raw)continue;
                unsigned result=format==PSMCT24 ? rgba&0xff000000u : layer.color&0xff000000u;
                const int alpha=int(layer.color>>24);
                for(const unsigned shift:{0u,8u,16u}) {
                    const int source=int((layer.color>>shift)&255u),destination=int((rgba>>shift)&255u);
                    result|=unsigned(std::clamp(destination+(((source-destination)*alpha)>>7),0,255))<<shift;
                }
                rgba=result;if(alpha>=64) {raw=layer.z;z=float(layer.z);}
            }
            if(x>=28 && x<52 && y>=8 && y<28 && 425.f>=z) {
                rgba=format==PSMCT24 ? (rgba&0xff000000u)|0xe21b56u : 0x80e21b56u;z=425.f;
            }
            const auto at=unsigned(y)*width+unsigned(x);
            if(reference.color[at]!=rgba || reference.depth[at]!=z*depth_unit ||
               (!fractional && reference.exact[at]!=unsigned(z))) {
                std::fprintf(stderr,"Field feedback oracle format=%u zfmt=%u fractional=%u at=%d,%d expected=%08x/%g/%u got=%08x/%g/%u\n",
                    format,zfmt,unsigned(fractional),x,y,rgba,z,unsigned(z),reference.color[at],
                    reference.depth[at]/depth_unit,reference.exact[at]);
                throw std::runtime_error("Field overlap, FB_ONLY or later hardware depth disagrees with independent oracle");
            }
        }
        std::printf("PASS Field extrapolated feedback format=%u zfmt=%u fractional=%u ordered=%u; signed overlap, FB_ONLY, occlusion and later attachment depth\n",
            format,zfmt,unsigned(fractional),unsigned(saved[0] && !fractional));
    }
    g_gpu.field_feedback_ordered=saved[0];
    g_gpu.field_feedback_stock=saved[1];
}

void field_local_feedback_pixels() {
    initialize(PSMCT24,width,height,PSMZ16S);
    const auto local_pipeline=g_gpu.field_ordered_read_only;
    const auto interlock_pipeline=g_gpu.field_color_interlock;
    if (!local_pipeline && !interlock_pipeline) {
        need(!at1VkDeviceHasFeature(g_device,At1VkFeatureName_OrderedColorAttachmentRead),
             "expected Field destination-color pipeline on this device");
        std::puts("SKIP Field destination feedback: no ordered local-read or storage-interlock pipeline.");
        return;
    }
    Layer blocker;blocker.x=25;blocker.y=9;blocker.w=6;blocker.h=27;blocker.z=900;
    Layer effect;effect.image=at1_tim2_transfer::kNativeSourceBit|0x6643;effect.texels={0x404927f1,0xfb824119,0xd4e53058,0x904697cb};
    effect.z=200;effect.zwrite=false;effect.blend=Blend::reverse_over;
    // The effect extends outside the viewport. One half is in front of a
    // sloped depth writer and the other half tests against the background.
    effect.x=-4;effect.y=-2;effect.w=62;effect.h=55;
    blocker.dx=50;
    enum class Case { regular, mask_red, partial_red, write_depth };
    for(const auto variant:{Case::regular,Case::mask_red,Case::partial_red,Case::write_depth}) {
        const auto run=[&](bool local) {
            initialize(PSMCT24,width,height,PSMZ16S);
            g_gpu.field_ordered_read_only=local ? local_pipeline : nullptr;
            g_gpu.field_color_interlock=local ? interlock_pipeline : nullptr;
            auto current=effect;
            current.zwrite=variant==Case::write_depth;
            auto item=recipe(current,PSMCT24,14,PSMZ16S);
            if(variant==Case::mask_red)item.state.ctx[0].frame|=0xffull<<32;
            if(variant==Case::partial_red)item.state.ctx[0].frame|=0x0full<<32;
            auto foreground=recipe(blocker,PSMCT24,13,PSMZ16S);
            queue(foreground);
            queue(item);
            // The second signed draw must read the first draw's result.
            item.source.model[3][0]=6;
            queue(item);
            drew_local_field_feedback=false;measure_world=true;
            const auto encoder=encode();
            measure_world=false;
            auto &target=*SC.target().gen;
            const auto result=read_exact_planes(encoder,target);
            need(drew_local_field_feedback==(local && (variant==Case::regular || variant==Case::mask_red)),
                 "Field local color admission disagrees with material and device");
            return result;
        };
        const auto snapshot=run(false),attachment=run(true);
        need(attachment==snapshot && attachment.exact.size()==width*height,
             "Field destination color, D32 and raw R32 must agree with snapshots");
        need(attachment.color[width*5+5]!=background && attachment.exact[width*10+26]!=0,
             "signed Field test must shade visible pixels and retain its occluder");
    }
    g_gpu.field_ordered_read_only=local_pipeline;
    g_gpu.field_color_interlock=interlock_pipeline;
    std::cout<<"PASS Field destination color matches snapshots for overlapping, clipped, masked and Z-writing effects.\n";
}

void rectangle_feedback_pixels() {
    using Topology=scene_source::WorldTopology;
    unsigned identity=0x6500;
    for (auto topology:{Topology::triangles,Topology::strip,Topology::fan})
    for (unsigned transform=0;transform<7;++transform) {
        Layer layer;layer.blend=Blend::over;layer.color=0xb06c5990;
        auto item=recipe(layer,PSMCT24,identity++);
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        const auto vertices=mesh->vertices;
        // Native strip order A B C D, native fan A B D C.
        if (topology!=Topology::triangles) {
            mesh->count=4;
            mesh->vertices[2]=vertices[topology==Topology::strip ? 2 : 4];
            mesh->vertices[3]=vertices[topology==Topology::strip ? 4 : 2];
        }
        mesh->topology=topology;
        if (transform==1) {
            item.source.model[3][0]=-20; // viewport clipped
            mesh->guard_count=2;
            mesh->guard_previous={scene_source::Vector{-100,80,50,1},scene_source::Vector{100,-60,90,1}};
        }
        if (transform==2) {item.source.model[0][0]=-1;item.source.model[3][0]=60;}
        if (transform==3) { // Fold the far vertex onto the opposite triangle.
            const unsigned far_vertex=topology==Topology::triangles ? 4 : 3;
            mesh->vertices[far_vertex].local=mesh->vertices[topology==Topology::fan ? 1 : 0].local;
        }
        if (transform==4) item.source.model[1][0]=.125f;
        if (transform==5) {
            auto &projection=item.source.source.camera.projection;
            projection[0][3]=.01f;projection[3][3]=.8f;
        }
        if (transform==6) {
            auto &projection=item.source.source.camera.projection;
            projection[0][3]=.02f;projection[3][3]=-.3f;
            projection[0][0]=projection[1][1]=.3f;
        }
        item.source.geometry=mesh;
        const auto render=[&](bool separate) {
            initialize(PSMCT24);
            if (!separate) queue(item);
            else for (unsigned tri=0;tri<2;++tri) {
                const std::array<unsigned,3> indices=tri==0 ? std::array{0u,1u,2u} :
                    topology==Topology::triangles ? std::array{3u,4u,5u} :
                    topology==Topology::strip ? std::array{1u,2u,3u} : std::array{0u,2u,3u};
                auto piece=std::make_shared<scene_source::WorldGeometry>(*mesh);
                piece->topology=Topology::triangles;piece->count=3;
                for(unsigned j=0;j<3;++j)piece->vertices[j]=mesh->vertices[indices[j]];
                auto single=item;single.source.instance=single.source.resource=identity++;
                single.source.geometry=piece;
                queue(single);
            }
            return read(encode(),SC.target().gen->color,SC.target().gen->depth);
        };
        const auto reference=render(true);
        const auto combined=render(false);
        if (!std::ranges::any_of(reference.depth,[](float z){return z>0;}) ||
            combined.color!=reference.color || combined.depth!=reference.depth) {
            std::cerr<<"World feedback rectangle: topology="<<unsigned(topology)<<" transform="<<transform
                <<" changed RGBA="<<(combined.color!=reference.color)<<" changed D32="<<(combined.depth!=reference.depth)
                <<" max reference Z="<<*std::ranges::max_element(reference.depth)<<'\n';
            throw std::runtime_error("World feedback rectangle disagrees with individually painted triangles");
        }
    }
    std::puts("PASS World feedback rectangles: 21 list/strip/fan RGBA/D32 comparisons, including folded, clipped, mirrored, sheared, perspective and near-crossing geometry.");
}

template<class Render>
void measure_world_frames(unsigned warmup,unsigned samples,unsigned instances,unsigned materials,
                          std::string_view scene,Render render_frame) {
    constexpr unsigned batch=4;
    for(unsigned i=0;i<warmup;++i) {for(unsigned j=0;j<batch;++j)render_frame();fence();}
    std::cout<<"WORLD_WORKLOAD width=2560 height=1440 meshes="<<instances<<" materials="<<materials<<" triangles="<<2*instances<<" scene="<<scene<<" batch="<<batch
        <<" warmup="<<warmup<<" samples="<<samples<<" readback=0\n";
    world_color_copies=world_depth_copies=world_raster_draws=world_passes=world_field_passes=world_compute_dispatches=0;
    world_color_copy_bytes=world_depth_copy_bytes=0;pc_material_draws=0;
    pc_track_materials=measure_world=true;
    for(unsigned j=0;j<batch;++j)render_frame();
    fence();
    pc_track_materials=measure_world=false;
    std::cout<<"WORLD_COUNTS frames="<<batch<<" color_copies="<<world_color_copies<<" depth_copies="<<world_depth_copies
        <<" color_bytes="<<world_color_copy_bytes<<" depth_bytes="<<world_depth_copy_bytes
        <<" raster_draws="<<world_raster_draws<<" passes="<<world_passes
        <<" field_passes="<<world_field_passes<<" dispatches="<<world_compute_dispatches
        <<" pc_material_draws="<<pc_material_draws<<'\n';
    const auto cpu_time=[] {
        timespec stamp{};
        need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)==0,"World recording thread CPU clock");
        return stamp.tv_sec*1000.+stamp.tv_nsec/1e6;
    };
    using Ms=std::chrono::duration<double,std::milli>;
    struct FrameTiming {
        At1VkSubmissionIndex first{},last{};
        double wall_ms{},cpu_ms{};
    };
    for(unsigned i=0;i<samples;++i) {
        std::array<FrameTiming,batch> frames{};
        const auto batch_start=std::chrono::steady_clock::now();
        for(auto &frame:frames) {
            frame.first=last_submission+1;
            const auto start_cpu=cpu_time();
            const auto start=std::chrono::steady_clock::now();
            render_frame();
            const auto submitted=std::chrono::steady_clock::now();
            frame.cpu_ms=cpu_time()-start_cpu;
            frame.wall_ms=Ms(submitted-start).count();
            frame.last=last_submission;
            need(frame.last>=frame.first,"World frame must submit");
        }
        const auto fence_start=std::chrono::steady_clock::now();
        fence();
        const auto completed=std::chrono::steady_clock::now();
        // Keep logging outside the measured frame and the four-frame batch.
        for(const auto &frame:frames)
            std::cout<<"WORLD_FRAME "<<frame.first<<' '<<frame.last<<' '
                <<frame.wall_ms<<' '<<frame.cpu_ms<<'\n';
        std::cout<<"WORLD_BATCH "<<batch<<' '<<Ms(completed-batch_start).count()
            <<' '<<Ms(completed-fence_start).count()<<'\n';
    }
    at1VkFinishQueueTiming(g_device);
}

void benchmark(unsigned warmup,unsigned samples,unsigned instances,bool check_pixels=false) {
    initialize(PSMCT24,2560,1440);
    need(at1VkTextureGetWidth(SC.target().gen->color)==2560 && at1VkTextureGetHeight(SC.target().gen->color)==1440,
         "World benchmark must allocate a native QHD attachment");
    std::vector<Recipe> recipes;
    for(unsigned i=0;i<instances;++i) {
        Layer layer;layer.x=2+(i*7)%46;layer.y=2+(i*11)%30;layer.w=16;layer.h=14;layer.z=100+i;
        layer.color=((i%4?64u:128u)<<24)|(0x00483b24u+i*0x00010305u);layer.blend=Blend::over;
        layer.alpha_test=true;layer.alpha_fail=1;layer.reference=33+i%64;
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
    if(check_pixels) {
        // Phase four has the identity camera. Check one interior physical
        // sample per logical pixel against the authored raster equations.
        for(unsigned i=0;i<4;++i)render_frame();
        const auto pixels=read(at1VkBeginEncoding(g_device),SC.target().gen->color,SC.target().gen->depth,2560,1440);
        Pixels logical;
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto at=(y*30+15)*2560+x*40+20;
            logical.color.push_back(pixels.color[at]);
            logical.depth.push_back(pixels.depth[at]);
        }
        std::vector<Layer> layers;
        for(const auto &item:recipes) layers.push_back(item.layer);
        oracle(logical,layers,PSMCT24,"dense QHD World RGBA/D32",3);
        ::at1::VisualContent color,depth;
        color.bytes(std::as_bytes(std::span(pixels.color)));
        depth.bytes(std::as_bytes(std::span(pixels.depth)));
        std::cout<<"WORLD_PIXELS color="<<color.key()<<" d32="<<depth.key()<<'\n';
        return;
    }
    measure_world_frames(warmup,samples,instances,std::min(instances,64u),"dense",render_frame);
}
} // namespace pc_material_test
