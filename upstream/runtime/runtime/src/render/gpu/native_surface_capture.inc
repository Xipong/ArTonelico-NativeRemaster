namespace {
bool read_native_surface_pixels(At1HalTexture texture,unsigned width,unsigned height,
                                At1HalTextureAspect aspect,std::vector<std::uint32_t> &output) {
    if(!texture || !width || !height || width>16384 || height>16384)
        throw std::runtime_error("invalid native surface read extent");
    const auto pitch=(width*4u+255u)&~255u;
    const auto bytes=std::uint64_t(pitch)*height;
    struct Staging {
        At1HalBuffer value{};
        bool mapped{};
        ~Staging() {if(mapped)at1HalBufferUnmap(value);if(value)at1HalBufferRelease(value);}
    } staging{make_buffer(bytes,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst)};
    if(!staging.value)return false;
    if(!g_commands.empty() || hw::scene_pending())submit();
    post::drain();
    g_live_submissions.admit();
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    auto source=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture=texture;source.aspect=aspect;
    auto destination=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    destination.buffer=staging.value;
    destination.layout={0,pitch,height};
    const At1HalExtent3D extent{width,height,1};
    at1HalEncoderCopyTextureToBuffer(encoder,&source,&destination,&extent);
    auto commands=at1HalEncoderFinish(encoder,nullptr);
    require_live_device();
    g_live_submissions.submit(commands);
    at1HalCommandBufferRelease(commands);at1HalEncoderRelease(encoder);
    struct Result {bool done{},success{};} result;
    auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void *context) {
        auto &result=*static_cast<Result *>(context);
        result.success=status==At1HalMapAsyncStatus_Success;result.done=true;
    };
    callback.userdata1=&result;
    at1HalBufferMapAsync(staging.value,At1HalMapMode_Read,0,bytes,callback);
    while(!result.done)pump();
    if(!result.success)return false;
    staging.mapped=true;
    const auto *pixels=at1HalBufferGetConstMappedRange(staging.value,0,bytes);
    if(!pixels)return false;
    output.resize(std::size_t(width)*height);
    for(unsigned row=0;row<height;++row)
        std::memcpy(output.data()+std::size_t(row)*width,static_cast<const std::uint8_t *>(pixels)+std::size_t(row)*pitch,width*4u);
    return true;
}
}

// One ordered read of the selected color version serves the entire span.
::at1::display_resources::CapturedTiles capture_span(const ::at1::display_resources::CaptureSpan &request) {
    using namespace ::at1::backdrop;
    if(!request.valid())throw std::logic_error("invalid native capture span");
    flush_all();
    const auto image=hw::scene_read_color(request.color.value);
    if(!image || image.logical_w!=width || image.logical_h!=height || !image.scale ||
       !image.width || !image.height || !std::isfinite(image.x_scale) || image.x_scale<=0)
        throw std::runtime_error("native capture surface is unavailable");
    auto &cache=g_surface_readbacks[request.color==request.resources->colors[1] ? 1 : 0];
    if(cache.image.resource!=image.resource || cache.image.generation!=image.generation ||
       cache.image.owner!=image.owner) {
        // Retaining the selected value forces subsequent writers to detach.
        // The entire linear image can serve later spans of the same version;
        // an intervening writer obtains a different generation automatically.
        SurfaceReadback next;
        next.image=image;
        if(!read_native_surface_pixels(image.color,image.width,image.height,At1HalTextureAspect_All,next.pixels))return {};
        cache=std::move(next);
    }
    // The authored capture takes sample zero at each source texel. At higher
    // density that is x+0.5/scale, followed by the surface's horizontal chart.
    // Preserve this sampling position rather than selecting the texel center.
    std::vector<std::uint8_t> result(request.count*tile_bytes);
    auto *output=result.data();
    for(unsigned i=request.first_tile;i<request.first_tile+request.count;++i) {
        const auto left=(i%columns)*tile,top=(i/columns)*tile;
        std::array<std::uint32_t,tile> source_columns;
        for(unsigned x=0;x<tile;++x) {
            const float px=(float((left+x)*image.scale)+.5f)/float(image.scale);
            const float projected=image.x_scale*px+.5f*(1.f-image.x_scale)*float(image.logical_w);
            source_columns[x]=std::min(std::uint32_t(projected*float(image.width)/float(image.logical_w)),image.width-1);
        }
        for(unsigned y=0;y<tile;++y) {
            const float py=(float((top+y)*image.scale)+.5f)/float(image.scale);
            const auto sy=std::min(std::uint32_t(py*float(image.height)/float(image.logical_h)),image.height-1);
            const auto *row=cache.pixels.data()+std::size_t(sy)*image.width;
            for(const auto sx:source_columns) {
                const auto pixel=row[sx];
                for(unsigned channel=0;channel<pixel_bytes;++channel)*output++=std::uint8_t(pixel>>(channel*8));
            }
        }
    }
    if(request.retain_raster && !cache.raster) cache.raster=std::make_shared<const hw::SceneColorRead>(cache.image);
    return {std::move(result),request.retain_raster ? cache.raster : nullptr};
}

void surface_state(ps2::state::Stream &state) {
    std::vector<hw::SceneSurfaceValue> values;
    std::vector<hw::SceneSurfaceBinding> bindings;
    flush_all();
    if (state.saving()) {
        // Checkpoints explicitly consume integer depth. Ordinary captures
        // only read color, and never require this derived representation.
        if (!g_commands.empty() || hw::scene_pending()) submit();
        post::drain();
        g_live_submissions.admit();
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        if (!encoder) throw std::runtime_error("Cannot begin native surface depth export");
        for (const auto &binding:hw::scene_surface_bindings())
            if (binding.color) hw::scene_export_depth(encoder,binding.color);
        const auto commands=at1HalEncoderFinish(encoder,nullptr);
        at1HalEncoderRelease(encoder);
        if (!commands) throw std::runtime_error("Cannot finish native surface depth export");
        require_live_device();
        g_live_submissions.submit(commands);
        at1HalCommandBufferRelease(commands);
    }
    if(state.saving())for(const auto &binding:hw::scene_surface_bindings()) {
        if(!binding.color)continue;
        const auto surface=hw::scene_read_surface(binding.color);
        if(!surface)throw std::runtime_error("native surface snapshot has no live resource");
        bindings.push_back(binding);
        const auto &image=surface.color;
        auto &value=values.emplace_back();
        value.color_resource=image.resource;value.depth_resource=surface.depth_resource;
        value.width=image.width;value.height=image.height;
        value.logical_w=image.logical_w;value.logical_h=image.logical_h;value.scale=image.scale;
        value.x_scale=image.x_scale;value.exact_float=surface.exact_float;value.widescreen=surface.widescreen;
        if(!read_native_surface_pixels(image.color,image.width,image.height,At1HalTextureAspect_All,value.color) ||
           !read_native_surface_pixels(surface.integer,image.width,image.height,At1HalTextureAspect_All,value.integer) ||
           !read_native_surface_pixels(surface.depth,image.width,image.height,At1HalTextureAspect_DepthOnly,value.depth))
            throw std::runtime_error("Cannot capture native surface state");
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
        state.vec(value.color);state.vec(value.integer);state.vec(value.depth);
        const auto pixels=std::size_t(value.width)*value.height;
        if(value.color.size()!=pixels || value.integer.size()!=pixels || value.depth.size()!=pixels)
            throw std::runtime_error("native surface snapshot has incomplete planes");
    });
    if(values.size()!=bindings.size())throw std::runtime_error("incomplete native surface state");
    for(std::size_t i=0;i<values.size();++i) {
        const auto &v=values[i];const auto &b=bindings[i];
        if(v.color_resource!=b.color || v.depth_resource!=b.depth ||
           v.logical_w!=b.width || v.logical_h!=b.height)
            throw std::runtime_error("native surface state has a different source owner");
        for(std::size_t j=0;j<i;++j) {
            if(bindings[j].color==b.color)throw std::runtime_error("duplicate native color state");
            if(values[j].depth_resource==v.depth_resource &&
               (values[j].width!=v.width || values[j].height!=v.height ||
                values[j].integer!=v.integer || values[j].depth!=v.depth))
                throw std::runtime_error("native surface state has inconsistent shared depth");
        }
    }
    if(state.loading()) {
        wait_idle();g_surface_readbacks={};
        hw::scene_surface_bindings({});
        for(const auto &binding:bindings) {
            hw::scene_surface_binding(binding);
            if(g_native_display && (binding.color==g_native_display->resources->colors[0].value ||
                binding.color==g_native_display->resources->colors[1].value))
                hw::scene_surface_owner(binding.color,g_native_display->resources);
            else for(const auto &[object,lease] : ::at1::surface_resources::owners)
                if(binding.color==lease->color.value)hw::scene_surface_owner(binding.color,lease);
        }
        hw::scene_restore_surface_values(std::move(values));
    }
}
