namespace {
struct SurfacePlaneReadback {
    At1VkTexture texture{};
    unsigned width{},height{};
    At1VkTextureAspect aspect{};
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    Buffer staging;
    std::span<std::uint32_t> pixels;

    std::uint64_t bytes() const {return std::uint64_t(width)*height*sizeof(std::uint32_t);}

    bool prepare() {
        if(!texture || !width || !height || width>16384 || height>16384)
            throw std::runtime_error("invalid native surface read extent");
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=bytes();descriptor.usage=At1VkBufferUsage_CopyDst;
        descriptor.memory=At1VkMemory_Readback;
        auto buffer=at1VkDeviceCreateBuffer(g_device,&descriptor);
        if(!buffer)return false;
        staging=Buffer(buffer,at1VkBufferRelease);
        return true;
    }
    void encode(At1VkEncoder encoder) const {
        auto source=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        source.texture=texture;source.aspect=aspect;
        auto destination=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=staging.get();
        // Native Vulkan accepts tightly packed rows for all three 32-bit planes.
        destination.layout={0,width*4u,height};
        const At1VkExtent3D extent{width,height,1};
        at1VkEncoderCopyTextureToBuffer(encoder,&source,&destination,&extent);
    }
    bool map() {
        if(!at1VkBufferInvalidate(staging.get(),0,bytes()))return false;
        auto *data=static_cast<std::uint32_t *>(at1VkBufferHostPointer(staging.get()));
        if(!data)return false;
        pixels={data,std::size_t(width)*height};
        return true;
    }
};

template<class Export>
bool read_surface_planes(std::span<SurfacePlaneReadback> planes,Export export_depth) {
    if(planes.empty())return true;
    for(auto &plane:planes)if(!plane.prepare())return false;
    if(!g_commands.empty() || hw::scene_pending())submit();
    post::drain();
    g_live_submissions.admit();
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>;
    using Commands=std::unique_ptr<std::remove_pointer_t<At1VkCommandBuffer>,decltype(&at1VkCommandBufferRelease)>;
    Encoder encoder(at1VkBeginEncoding(g_device),at1VkEncoderRelease);
    if(!encoder)return false;
    export_depth(encoder.get());
    for(const auto &plane:planes)plane.encode(encoder.get());
    Commands commands(at1VkEncoderFinish(encoder.get()),at1VkCommandBufferRelease);
    if(!commands)return false;
    require_live_device();
    const auto producing=g_live_submissions.submit(commands.get());
    wait_for_readback(producing);
    return std::ranges::all_of(planes,[](auto &plane){return plane.map();});
}

bool read_native_surface_pixels(At1VkTexture texture,unsigned width,unsigned height,
                                At1VkTextureAspect aspect,std::vector<std::uint32_t> &output) {
    SurfacePlaneReadback plane{texture,width,height,aspect};
    if(!read_surface_planes({&plane,1},[](At1VkEncoder){}))return false;
    output.assign(plane.pixels.begin(),plane.pixels.end());
    return true;
}
}

// Select the source once at the ordered FIFO head. The display pump may run
// between slices; the next slice continues recording this same color lease.
SourceProgress capture_span_until(const ::at1::display_resources::CaptureSpan &request,
        ::at1::display_resources::RasterLease &selected,::at1::display_resources::CapturedTiles &result,
        PresentationClock::time_point deadline) {
    using namespace ::at1::backdrop;
    if(!request.valid())throw std::logic_error("invalid native capture span");
    auto &cache=g_surface_readbacks[request.color==request.resources->colors[1] ? 1 : 0];
    if(!selected) {
        flush_all();
        const auto image=hw::scene_read_color(request.color.value);
        if(!image || image.logical_w!=width || image.logical_h!=height || !image.scale ||
           !image.width || !image.height || !std::isfinite(image.x_scale) || image.x_scale<=0)
            throw std::runtime_error("native capture surface is unavailable");
        if(cache.color_serial==image.color_serial)selected=cache.raster.lock();
        if(!selected) {
            // Only a published backdrop can leave the graphics owner.
            if(request.retain_raster) selected=g_capture_readback.retain_raster<const hw::CapturedSceneColor>(image);
            else selected=std::make_shared<const hw::CapturedSceneColor>(image);
        }
    }
    // Previous tiles have already been committed to guest memory. A new
    // version contributes only the unconsumed suffix. An independent earlier
    // request can broaden that interval without invalidating held readers.
    if(cache.color_serial!=selected->color_serial || request.first_tile<cache.first_tile)
        cache={selected->color_serial,{},request.first_tile,{}};
    // The byte cache can survive a write to the bank. Only an in-flight
    // capture or a backdrop consumer may keep the underlying color sealed.
    if(request.retain_raster)cache.raster=selected;
    if(!cache.rgb) {
        const hitch_history::Scope capture("capture-readback","graphics",render_source_frame(),
            std::uint64_t(selected->width)*selected->height*4,(tile_count-cache.first_tile)*tile_bytes);
        CaptureWork work{*selected,cache};
        const auto progress=submit_until(deadline,&work);
        if(progress!=SourceProgress::complete)return progress;
        if(!cache.rgb)throw std::runtime_error("Cannot submit native capture");
    }
    result={cache.rgb,request.retain_raster ? selected : nullptr,
            (request.first_tile-cache.first_tile)*tile_bytes,request.count*tile_bytes};
    return SourceProgress::complete;
}

::at1::display_resources::CapturedTiles capture_span(const ::at1::display_resources::CaptureSpan &request) {
    ::at1::display_resources::RasterLease selected;
    ::at1::display_resources::CapturedTiles result;
    while(capture_span_until(request,selected,result,PresentationClock::time_point::max())!=SourceProgress::complete) {}
    return result;
}

// Match the DepthExport shader's roundEven(depth * 2^24), independent of
// the emulation thread's current floating-point rounding mode.
static std::uint32_t checkpoint_raw_depth(std::uint32_t bits) {
    const auto value=std::bit_cast<float>(bits);
    if(!(value>0.f))return 0;
    if(value>=1.f)return 0xffffffu;
    const auto scaled=value*16777216.f;
    const auto whole=static_cast<std::uint32_t>(scaled);
    const auto fraction=scaled-float(whole);
    return std::min(0xffffffu,whole+unsigned(fraction>.5f || (fraction==.5f && (whole&1))));
}

void surface_state(ps2::state::Stream &state) {
    std::vector<hw::SceneSurfaceValue> values;
    std::vector<hw::SceneSurfaceBinding> bindings;
    std::vector<SurfacePlaneReadback> planes;
    struct CheckpointSurface {
        hw::SceneSurfaceRead live;
        hw::SceneCheckpointPlanes data;
        std::array<std::size_t,3> plane_indices{};
        bool omit_raw{};
    };
    std::vector<CheckpointSurface> sources;
    const auto plane_pixels=[&](std::size_t surface,unsigned slot) {
        return sources[surface].data.planes[slot].pixels;
    };
    flush_all();
    if(state.saving()) {
        // Retire source work and its expired publishers before enumerating the
        // live checkpoint owners. Resolves appended below share a second tape.
        if(!g_commands.empty() || hw::scene_pending())submit();
        const auto plane_index=[&](At1VkTexture texture,unsigned width,unsigned height,At1VkTextureAspect aspect) {
            // A shared native Z allocation has one pair of physical textures even
            // when several serialized color owners reference its data.
            for(std::size_t i=0;i<planes.size();++i) {
                const auto &plane=planes[i];
                if(plane.texture==texture && plane.aspect==aspect && plane.width==width && plane.height==height)
                    return i;
            }
            planes.push_back({texture,width,height,aspect});
            return planes.size()-1;
        };
        for(const auto &binding:hw::scene_surface_bindings()) {
            if(!binding.color)continue;
            bindings.push_back(binding);
            auto &value=values.emplace_back();
            auto &source=sources.emplace_back();
            if(const auto saved=hw::scene_saved_surface(binding.color)) {
                const auto &c=*saved.color;
                const auto &z=*saved.depth;
                source.data.planes={hw::SceneCheckpointPlane{saved.color,c.color},
                    hw::SceneCheckpointPlane{saved.depth,z.integer},
                    hw::SceneCheckpointPlane{saved.depth,z.depth}};
                source.data.exact_float=z.exact_float!=0;
                source.data.raster_depth=z.integer.empty();
                value.color_resource=c.color_resource;value.depth_resource=c.depth_resource;
                value.width=c.width;value.height=c.height;
                value.logical_w=c.logical_w;value.logical_h=c.logical_h;value.scale=c.scale;
                value.x_scale=c.x_scale;value.widescreen=c.widescreen;value.exact_float=z.exact_float;
                continue;
            }
            source.live=hw::scene_read_surface(binding.color);
            const auto &surface=source.live;
            if(!surface)throw std::runtime_error("native surface snapshot has no live resource");
            const auto &image=surface.color;
            value.color_resource=image.resource;value.depth_resource=surface.depth_resource;
            value.width=image.width;value.height=image.height;
            value.logical_w=image.logical_w;value.logical_h=image.logical_h;value.scale=image.scale;
            value.x_scale=image.x_scale;value.widescreen=surface.widescreen;
        }
        // Ordering a shared Z read can materialize another bank or restore an
        // independent raw ceiling. Select planes only after those writes run.
        if(!g_commands.empty() || hw::scene_pending())submit();
        for(std::size_t i=0;i<sources.size();++i) {
            auto &source=sources[i];
            if(!source.live)continue;
            const auto &surface=source.live;
            const auto &image=surface.color;
            source.data=hw::scene_checkpoint_planes(surface);
            values[i].exact_float=source.data.exact_float;
            const std::array textures{image.color,surface.integer,surface.depth};
            for(unsigned slot=0;slot<3;++slot) {
                if(source.data.planes[slot] || (slot==1 && source.data.raster_depth))continue;
                source.plane_indices[slot]=plane_index(textures[slot],image.width,image.height,
                    slot==2 ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_All);
            }
        }
        // Complete ordered reads first. Export/copy only missing planes.
        // A completed mapping becomes the exact owner's checkpoint lease;
        // subsequent saves can borrow it until a real writer revokes it.
        if(!read_surface_planes(planes,[&](At1VkEncoder encoder) {
            for(std::size_t i=0;i<sources.size();++i) {
                auto &source=sources[i];
                if(source.live && !source.data.raster_depth && !source.data.planes[1])
                    values[i].exact_float=source.data.exact_float=source.live.export_depth(encoder);
            }
        }))throw std::runtime_error("Cannot capture native surface state");
        for(auto &source:sources)for(unsigned slot=0;slot<3;++slot) {
            if(source.data.planes[slot] || (slot==1 && source.data.raster_depth))continue;
            const auto &plane=planes[source.plane_indices[slot]];
            source.data.planes[slot]={plane.staging,plane.pixels};
        }
        // Earlier formats require a complete raw array even when it can be
        // recovered from D32. Derive it once for all references to this Z.
        std::map<const std::uint32_t *,hw::SceneCheckpointPlane> derived;
        for(auto &source:sources) {
            const auto floating=source.data.planes[2].pixels;
            if(state.format_version>=ps2::state::raster_surface_depth_version) {
                // A legacy checkpoint or an unproved live pair may still have
                // numerically identical raw words. Canonicalize either input.
                source.omit_raw=source.data.raster_depth ||
                    std::ranges::equal(source.data.planes[1].pixels,floating,{},std::identity{},checkpoint_raw_depth);
                continue;
            }
            if(!source.data.raster_depth || source.data.planes[1])continue;
            auto &raw=derived[floating.data()];
            if(!raw) {
                auto words=std::make_shared<std::vector<std::uint32_t>>(floating.size());
                std::ranges::transform(floating,words->begin(),checkpoint_raw_depth);
                raw={words,*words};
            }
            source.data.planes[1]=raw;
        }
    }
    state.tag("surfaces");
    state.vec(bindings,[&](auto &b) {
        state.pod(b.color);state.pod(b.depth);state.pod(b.color_format);state.pod(b.depth_format);
        state.pod(b.width);state.pod(b.height);state.pod(b.display_chart);
        if(!b.color || !b.depth || !b.width || !b.height || b.width>4096 || b.height>4096 ||
            (b.color_format!=PSMCT32 && b.color_format!=PSMCT24 && b.color_format!=PSMCT16) ||
            (b.depth_format!=PSMZ32 && b.depth_format!=PSMZ24 && b.depth_format!=PSMZ16S))
            throw std::runtime_error("invalid native surface owner snapshot");
    });
    std::map<std::uint64_t,std::size_t> depth_owners;
    std::set<std::uint64_t> color_owners;
    std::size_t index=0;
    state.vec(values,[&](auto &value) {
        state.pod(value.color_resource);state.pod(value.depth_resource);
        state.pod(value.width);state.pod(value.height);state.pod(value.logical_w);state.pod(value.logical_h);
        state.pod(value.scale);state.pod(value.x_scale);state.pod(value.exact_float);state.pod(value.widescreen);
        if(!value.color_resource || !value.depth_resource || !value.width || !value.height ||
           value.width>16384 || value.height>16384 || !value.logical_w || !value.logical_h ||
           value.logical_w>4096 || value.logical_h>4096 ||
           !value.scale || value.scale>16 || !std::isfinite(value.x_scale) || value.x_scale<=0 ||
           value.exact_float>1 || value.widescreen>1)
            throw std::runtime_error("invalid native surface snapshot");
        if(index>=bindings.size())throw std::runtime_error("incomplete native surface state");
        const auto &binding=bindings[index];
        if(value.color_resource!=binding.color || value.depth_resource!=binding.depth ||
           value.logical_w!=binding.width || value.logical_h!=binding.height)
            throw std::runtime_error("native surface state has a different source owner");
        if(!color_owners.insert(binding.color).second)throw std::runtime_error("duplicate native color state");
        const auto [owner,first]=depth_owners.try_emplace(binding.depth,index);
        const bool stores_depth=first || state.format_version<ps2::state::shared_surface_depth_version;
        const auto pixels=std::size_t(value.width)*value.height;
        if(state.saving()) {
            for(unsigned slot=0;slot<(stores_depth ? 3u : 1u);++slot) {
                if(slot==1 && sources[index].omit_raw) {
                    state.count(0);
                    continue;
                }
                const auto data=plane_pixels(index,slot);
                if(data.size()!=pixels)throw std::runtime_error("incomplete checkpoint plane");
                state.count(data.size());
                state.bytes(const_cast<std::uint32_t *>(data.data()),data.size_bytes());
            }
            if(!first) {
                for(unsigned slot=1;slot<3;++slot) {
                    if(slot==1 && sources[index].omit_raw && sources[owner->second].omit_raw)continue;
                    const auto a=plane_pixels(owner->second,slot),b=plane_pixels(index,slot);
                    if(a.size()!=b.size() || (a.data()!=b.data() && !std::ranges::equal(a,b)))
                        throw std::runtime_error("inconsistent shared native depth");
                }
            }
        } else {
            const auto read=[&](auto &plane) {
                state.bounded_vec(plane,static_cast<std::uint32_t>(pixels));
                if(plane.size()!=pixels)throw std::runtime_error("incomplete checkpoint plane");
            };
            read(value.color);
            if(stores_depth) {
                const bool optional_raw=state.format_version>=ps2::state::raster_surface_depth_version;
                state.bounded_vec(value.integer,static_cast<std::uint32_t>(pixels));
                if(value.integer.size()!=pixels && !(optional_raw && value.integer.empty()))
                    throw std::runtime_error("incomplete checkpoint raw depth");
                read(value.depth);
            }
        }
        ++index;
    });
    if(values.size()!=bindings.size())throw std::runtime_error("incomplete native surface state");
    for(const auto &value:values) {
        const auto &owner=values[depth_owners.at(value.depth_resource)];
        if(&owner==&value)continue;
        if(owner.width!=value.width || owner.height!=value.height ||
           (state.format_version>=ps2::state::shared_surface_depth_version && owner.exact_float!=value.exact_float) ||
           (state.loading() && !value.integer.empty() && (value.integer!=owner.integer || value.depth!=owner.depth)))
            throw std::runtime_error("native surface state has inconsistent shared depth");
    }
    if(state.saving()) {
        // Publish only after validating the complete checkpoint and shared Z.
        for(const auto &source:sources)
            if(source.live)hw::scene_publish_checkpoint_planes(source.live,source.data);
    }
    const auto restored_owner=[&](std::uint64_t color) -> std::shared_ptr<const void> {
        if(g_display_resources && (color==g_display_resources->colors[0].value ||
            color==g_display_resources->colors[1].value))return g_display_resources;
        for(const auto &[object,lease]: ::at1::surface_resources::owners)
            if(color==lease->color.value)return lease;
        return {};
    };
    // A selected texture can name a source allocation which had no GPU
    // backing yet. Distinguish that case from a missing stored color plane.
    if(state.format_version>=ps2::state::projected_strip_version) {
        for(auto &[thread,strip]:projected_strip::parked)if(const auto color=strip.texture.surface) {
            const auto bank=std::ranges::find(bindings,color,&hw::SceneSurfaceBinding::color);
            const auto depth=bank==bindings.end() ? 0 : bank->depth;
            auto saved_depth=depth;
            state.pod(saved_depth);
            if(saved_depth!=depth)throw std::runtime_error("Saved projected strip lost its surface binding");
            if(state.loading()) {
                auto &next=::at1::display_resources::detail::next_surface;
                ::at1::display_resources::detail::reserve(next,std::max(color,depth));
                if(!depth)projected_strip::restore_surface(color,restored_owner(color));
            }
        }
    }
    if(state.loading()) {
        wait_idle();g_surface_readbacks={};
        hw::scene_surface_bindings({});
        for(const auto &binding:bindings) {
            hw::scene_surface_binding(binding);
            if(auto pinned=projected_strip::restore_surface(binding.color,restored_owner(binding.color)))
                hw::scene_surface_owner(binding.color,pinned);
        }
        hw::scene_restore_surface_values(std::move(values));
    }
}
