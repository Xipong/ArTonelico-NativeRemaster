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

// Native surface readback. The source request already owns its display
// lifetime and bank choice; no transfer address is resolved here.
bool capture_tile(const ::at1::display_resources::CaptureTile &request,std::span<std::uint8_t,768> output) {
    if(!request.valid())throw std::logic_error("invalid native capture tile");
    flush_all();
    const auto image=hw::scene_read_color(request.color.value);
    if(!image || image.logical_w!=640 || image.logical_h!=448 || !image.scale ||
       !image.width || !image.height || !std::isfinite(image.x_scale) || image.x_scale<=0)
        throw std::runtime_error("native capture surface is unavailable");
    auto &cache=g_surface_readbacks[request.color==request.resources->colors[1] ? 1 : 0];
    if(cache.image.resource!=image.resource || cache.image.generation!=image.generation ||
       cache.image.owner!=image.owner) {
        // Retaining the selected value forces subsequent writers to detach.
        // The entire linear image can serve later tiles of the same version;
        // an intervening writer obtains a different generation automatically.
        SurfaceReadback next;
        next.image=image;
        if(!read_native_surface_pixels(image.color,image.width,image.height,At1HalTextureAspect_All,next.pixels))return false;
        cache=std::move(next);
    }
    // The authored capture takes sample zero at each source texel. At higher
    // density that is x+0.5/scale, followed by the surface's horizontal chart.
    // Preserve this sampling position rather than selecting the texel center.
    for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
        const float px=(float((request.x+x)*image.scale)+.5f)/float(image.scale);
        const float py=(float((request.y+y)*image.scale)+.5f)/float(image.scale);
        const float projected=image.x_scale*px+.5f*(1.f-image.x_scale)*float(image.logical_w);
        const auto sx=std::min(std::uint32_t(projected*float(image.width)/float(image.logical_w)),image.width-1);
        const auto sy=std::min(std::uint32_t(py*float(image.height)/float(image.logical_h)),image.height-1);
        const auto pixel=cache.pixels[std::size_t(sy)*image.width+sx];
        for(unsigned channel=0;channel<3;++channel)output[(y*16+x)*3+channel]=std::uint8_t(pixel>>(channel*8));
    }
    return true;
}

void surface_state(ps2::state::Stream &state) {
    std::vector<hw::SceneSurfaceValue> values;
    flush_all();
    if(state.saving())for(const auto &binding:hw::scene_surface_bindings()) {
        if(!binding.color)continue;
        const auto surface=hw::scene_read_surface(binding.color);
        if(!surface)throw std::runtime_error("native surface snapshot has no live resource");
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
    state.vec(values,[&](auto &value) {
        state.pod(value.color_resource);state.pod(value.depth_resource);
        state.pod(value.width);state.pod(value.height);state.pod(value.logical_w);state.pod(value.logical_h);
        state.pod(value.scale);state.pod(value.x_scale);state.pod(value.exact_float);state.pod(value.widescreen);
        if(!value.color_resource || !value.depth_resource || !value.width || !value.height ||
           value.width>16384 || value.height>16384 || value.logical_w!=640 || value.logical_h!=448 ||
           !value.scale || value.scale>16 || !std::isfinite(value.x_scale) || value.x_scale<=0 ||
           value.exact_float>1 || value.widescreen>1)
            throw std::runtime_error("invalid native surface snapshot");
        state.vec(value.color);state.vec(value.integer);state.vec(value.depth);
        const auto pixels=std::size_t(value.width)*value.height;
        if(value.color.size()!=pixels || value.integer.size()!=pixels || value.depth.size()!=pixels)
            throw std::runtime_error("native surface snapshot has incomplete planes");
    });
    if(values.size()!=0 && values.size()!=2)throw std::runtime_error("incomplete native display state");
    if(state.loading()) {
        wait_idle();g_surface_readbacks={};
        std::array<hw::SceneSurfaceBinding,2> bindings{};
        if(values.size()==2) {
            if(values[0].color_resource==values[1].color_resource ||
               values[0].depth_resource!=values[1].depth_resource ||
               values[0].width!=values[1].width || values[0].height!=values[1].height ||
               values[0].integer!=values[1].integer || values[0].depth!=values[1].depth)
                throw std::runtime_error("native display state has inconsistent shared depth");
            for(unsigned bank=0;bank<2;++bank) {
                if(g_native_display && (values[bank].color_resource!=g_native_display->resources->colors[bank].value ||
                   values[bank].depth_resource!=g_native_display->resources->depth.value))
                    throw std::runtime_error("native display state has a different source owner");
                bindings[bank]={values[bank].color_resource,values[bank].depth_resource,
                    bank ? 0u : 140u*32u,10,PSMCT24,280*32,PSMZ16S,
                    values[bank].logical_w,values[bank].logical_h};
            }
        }
        hw::scene_surface_bindings(bindings);
        hw::scene_restore_surface_values(std::move(values));
    }
}
