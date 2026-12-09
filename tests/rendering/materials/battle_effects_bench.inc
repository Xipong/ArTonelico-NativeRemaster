// Fixed stress reconstructions, not captures of projection or battle state.
// Render original World particles and an arena-sized ordered feedback stack.
namespace pc_material_test {
// Read the actual non-indexed draw arguments produced by the device.
// Probe copies are appended after this frame's draws, outside the counters.
void read_battle_indirect(At1VkEncoder encoder,std::span<const IndirectCall> calls,BattleGpuWork &work) {
    if (calls.empty()) {submit(encoder);return;}
    std::uint64_t size=0;
    for (const auto &call:calls) {
        need(call.encoder==encoder,"indirect observation crossed an encoder boundary");
        size+=(4ull*call.capacity+bool(call.counts))*sizeof(std::uint32_t);
    }
    const auto output=gpu::make_buffer(size,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
    std::uint64_t offset=0;
    for (const auto &call:calls) {
        const auto bytes=4ull*call.capacity*sizeof(std::uint32_t);
        at1VkEncoderCopyBufferToBuffer(encoder,call.arguments,call.offset,output,offset,bytes);
        offset+=bytes;
        if (call.counts) {
            at1VkEncoderCopyBufferToBuffer(encoder,call.counts,call.count_offset,output,offset,sizeof(std::uint32_t));
            offset+=sizeof(std::uint32_t);
        }
    }
    submit(encoder);
    std::vector<std::uint32_t> words(size/sizeof(std::uint32_t));
    need(read_replay_buffer(output,size,words.data()),"read battle indirect arguments");
    at1VkBufferRelease(output);
    std::size_t first=0;
    for (const auto &call:calls) {
        const auto end=first+4ull*call.capacity;
        const auto draw_count=call.counts ? words[end] : call.capacity;
        need(draw_count<=call.capacity,"draw count exceeds reserved arguments");
        for (unsigned i=0;i<draw_count;++i) {
            const auto arg=first+4ull*i;
            const auto vertices=std::uint64_t(words[arg])*words[arg+1];
            work.indirect_records+=vertices!=0;
            work.indirect_vertices+=vertices;
        }
        first=end+bool(call.counts);
    }
}

void battle_effects_bench(std::string_view workload,const char *image_file,unsigned warmup,unsigned samples,
                          bool count_work=false,bool copy_control=false) {
    constexpr unsigned w=2560,h=1440,tex=128,sx=w/width,sy=h/height;
    constexpr unsigned frames=4;
    // Shurelia's Hymnos in the opening Elma-2 battle inspires this synthetic stress scene.
    const bool particles=workload=="hymnos-particles";
    need(particles || workload=="arena-feedback","unknown battle effect workload");
    initialize(PSMCT24,w,h,PSMZ16S);
    need(at1VkTextureGetWidth(SC.target().gen->color)==w && at1VkTextureGetHeight(SC.target().gen->color)==h,
         "battle fixture requires native QHD");
    const auto image_base=at1_tim2_transfer::kNativeSourceBit|0x5050;
    const unsigned material_count=particles ? 2 : 1;
    std::array<std::uint8_t,2*tex*tex*4> rgba{};
    if (std::string_view(image_file)!="-") {
        std::ifstream input(image_file,std::ios::binary);
        need(input.read(reinterpret_cast<char *>(rgba.data()),rgba.size()).good() &&
             input.peek()==std::char_traits<char>::eof(),"two exact RGBA8 retail textures required");
    } else for (unsigned page=0;page<2;++page) for (unsigned y=0;y<tex;++y) for (unsigned x=0;x<tex;++x) {
        const int dx=int(x)-64,dy=int(y)-64;
        const int radius=dx*dx+dy*dy;
        const auto i=4*(page*tex*tex+y*tex+x);
        rgba[i]=std::uint8_t(124u+page*44u+(x&31u));
        rgba[i+1]=std::uint8_t(53u+(y&31u));
        rgba[i+2]=std::uint8_t(158u+(y&63u));
        rgba[i+3]=std::uint8_t(std::clamp((4096-radius)/28,0,128));
    }
    for (unsigned i=0;i<material_count;++i)
        gpu::publish_image({{image_base+i,0,0},tex,tex,PSMCT32,
            std::span(rgba).subspan(i*tex*tex*4,tex*tex*4)});

    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->count=4;mesh->topology=scene_source::WorldTopology::strip;
    for (unsigned i=0;i<4;++i) {
        auto &v=mesh->vertices[i];
        v.local={(i&1)?1.f:-1.f,(i&2)?1.f:-1.f,0,1};
        v.uv={float(i&1),float((i>>1)&1)};v.rgba=0x80808080u;v.fog=255.f;
    }
    Layer occluder;
    occluder.x=25;occluder.y=9;occluder.w=6;occluder.h=27;occluder.z=900;
    occluder.color=0x804fa367;
    auto blocker=recipe(occluder,PSMCT24,0x5000,PSMZ16S);

    const unsigned count=particles ? 68u : 12u;
    std::vector<Recipe> effects;
    for (unsigned i=0;i<count;++i) {
        Layer layer;
        // The particle workload is anchored to the 68 matching
        // strips retained from frame 30525; no source coordinates are assumed.
        layer.x=8+float((i*7)%27);layer.y=6+float((i*11)%18);
        layer.w=particles ? 26.f+float(i%5) : 92.f;
        layer.h=particles ? 23.f+float(i%3) : 67.f;
        layer.z=200+float(i*3);
        layer.zwrite=false;
        layer.blend=particles ? Blend::add : i%2 ? Blend::reverse_over : Blend::reverse;
        if(!particles) {
            layer.x=-14+float(i%4)*4;layer.y=-9+float(i%3)*3;
        }
        auto item=recipe(layer,PSMCT24,0x6000+i,PSMZ16S);
        auto &source=item.source;
        auto &state=item.state.ctx[0];
        item.state.prim=source.prim=particles ? 0x174u : source.prim|16u;
        state.tex0=(1ull<<14)|(7ull<<26)|(7ull<<30)|(1ull<<34);
        state.tex1=(1u<<5)|(1u<<6);
        state.clamp=1u|(1u<<2);
        source.image_source={image_base+(particles ? i/34 : 0),0,0};
        if(particles) {
            source.geometry=mesh;
            source.space=scene_source::WorldSpace::particle;
            source.source.kind=scene_source::actor_strip;
            source.anchor={layer.x+layer.w/2,layer.y+layer.h/2,layer.z,1};
            const float tilt=i%2 ? .6f : -.6f;
            source.particle.extent_rotation={layer.w/2,layer.h/2,.8f,tilt};
            source.uv_transform={float(tex),float(tex),0,0};
            source.tint=70u|(20u<<8)|(150u<<16)|((64u+i%49u)<<24);
        }
        effects.push_back(std::move(item));
    }

    std::uint64_t frame=0;
    const auto record_frame=[&] {
        blocker.source.frame=++frame;
        queue(blocker);
        for (auto &effect:effects) {
            auto &source=effect.source;
            source.frame=frame;
            auto &camera=source.source.camera;
            camera.sample=frame;
            camera.view[3][0]=float(frame%frames)*.5f;
            queue(effect);
        }
        return encode();
    };
    const auto render_frame=[&] {submit(record_frame());};
    if (samples) {
        measure_world_frames(warmup,samples,count+1,material_count,workload,render_frame);
        return;
    }
    for (unsigned i=0;i<frames;++i)render_frame();
    if (count_work) {
        fence();
        At1VkTexture scratch{};
        if (copy_control) {
            auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
            d.size={w,h,1};d.format=At1VkTextureFormat_RGBA8Unorm;d.usage=At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc;
            scratch=at1VkDeviceCreateTexture(g_device,&d);
            need(scratch,"allocate positive-control copy destination");
        }
        BattleGpuWork total;
        for (unsigned i=0;i<frames;++i) {
            BattleGpuWork frame_work;
            std::vector<IndirectCall> calls;
            capture_indirect_calls=&calls;
            battle_gpu_work=&frame_work;
            const auto encoder=record_frame();
            if (scratch) {
                auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=SC.target().gen->color;
                auto dst=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=scratch;
                const At1VkExtent3D extent{w,h,1};
                at1VkEncoderCopyTextureToTexture(encoder,&src,&dst,&extent);
            }
            capture_indirect_calls=nullptr;
            battle_gpu_work=nullptr;
            need(calls.size()==frame_work.indirect_calls,"battle indirect calls must all have recorded arguments");
            const auto before=last_submission;
            read_battle_indirect(encoder,calls,frame_work);
            need(last_submission>before,"battle GPU-work frame did not submit");
            // Only the renderer submit itself; readback is not workload.
            frame_work.submits=1;
            total+=frame_work;
        }
        fence();
        if (scratch) at1VkTextureRelease(scratch);
        std::cout<<"BATTLE_GPU_WORK frames="<<frames<<" submits="<<total.submits
                 <<" passes="<<total.passes<<" rectangle_clears="<<total.rectangle_clears
                 <<" direct_draws="<<total.direct_draws<<" direct_vertices="<<total.direct_vertices
                 <<" indirect_calls="<<total.indirect_calls<<" indirect_records="<<total.indirect_records
                 <<" indirect_vertices="<<total.indirect_vertices
                 <<" dispatches="<<total.dispatches<<" workgroups="<<total.workgroups
                 <<" cull_workgroups="<<total.cull_workgroups<<" image_copies="<<total.image_copies
                 <<" copied_texels="<<total.copied_texels<<" attachment_copy_bytes="<<total.attachment_copy_bytes
                 <<" buffer_copy_bytes="<<total.buffer_copy_bytes<<'\n';
    }
    // Sample a full cycle after warmup and work counting. These readbacks
    // never run in a measured frame or modify the counted command stream.
    for (unsigned i=0;i<frames;++i) {
        render_frame();
        const auto pixels=read(at1VkBeginEncoding(g_device),SC.target().gen->color,SC.target().gen->depth,w,h);
        std::size_t changed=0,covered=0;
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const auto k=std::size_t(y)*w+x;
            const auto c=pixels.color[k];
            const bool blocked=x>=25*sx && x<31*sx && y>=9*sy && y<36*sy;
            if (blocked) {
                need(c==((background&0xff000000u)|(occluder.color&0xffffffu)),
                     "battle effect changed opaque foreground");
                ++covered;
            } else changed+=c!=background;
            need(pixels.depth[k]==(blocked ? occluder.z*depth_unit : 0.f),
                 "transparent battle effect changed the depth plane");
        }
        need(covered==6*sx*27*sy && changed>w*h/20,"battle effect failed to cover the target");
        ::at1::VisualContent color,depth;
        color.bytes(std::as_bytes(std::span(pixels.color)));
        depth.bytes(std::as_bytes(std::span(pixels.depth)));
        std::cout<<"WORLD_PIXELS phase="<<(frame%frames)<<" color="<<color.key()
                 <<" d32="<<depth.key()<<" changed="<<changed<<'\n';
    }
}
}
