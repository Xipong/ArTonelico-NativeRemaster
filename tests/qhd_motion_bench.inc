// Optional --bench-qhd mode in engine_scene_motion_wgpu. No surface, window,
// game data or timed readback. Report one fence per image, not batch throughput.
#ifdef NDEBUG
#error "The motion fixture must run with its assertion oracles enabled."
#endif
void benchmark_qhd_motion(WGPUDevice device, WGPUQueue queue, bool gpu_timestamps) {
    constexpr unsigned W=3200,H=1800,columns=20,rows=12;
    constexpr gpu::PoseTarget layout{1,W,H};
    constexpr std::int64_t tick=16'666'667;
    constexpr std::array<Color,4> colors{{{37,83,149,255},{219,31,67,255},{11,191,107,255},{231,183,43,255}}};
    gpu::Painter painter; assert(painter.init(device,gpu::NearDepth::small,gpu::Interpolation::enabled));
    Texture target(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc,W,H);
    Texture depth(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment,W,H);
    const gpu::Pass pass{target.view,depth.view};
    std::array<std::shared_ptr<gpu::ImageMaterial>,2> materials;
    for(unsigned j=0;j<2;++j) {
        auto tex=colors;
        if(j) std::rotate(tex.begin(),tex.begin()+1,tex.end());
        materials[j]=std::make_shared<gpu::ImageMaterial>();
        assert(materials[j]->upload(painter.materials(),device,queue,2,2,std::as_bytes(std::span(tex)),false));
    }
    std::array<std::vector<gpu::Vertex>,2> poses;
    std::vector<gpu::PosePart> parts;
    for(unsigned i=0;i<columns*rows;++i) {
        const auto group=(i/8)%2;
        parts.push_back({{i+1,1,group+1,i*6,6},materials[group],gpu::Paint::solid});
        for(unsigned phase=0;phase<2;++phase) {
            const auto x=(i%columns)*160+8+phase*32, y=(i/columns)*150+8;
            for(unsigned corner:{0,1,2,1,3,2}) {
                const auto u=corner&1,v=corner>>1;
                poses[phase].push_back({2.f*(x+u*112)/W-1,1-2.f*(y+v*128)/H,.5f,
                                       float(u),float(v),1,1,1,1});
            }
        }
    }
    using Clock=std::chrono::steady_clock;
    std::vector<double> host,completed,gpu_time;
    constexpr unsigned reps=48, warmup=8, slots=3, samples=(reps-warmup)*slots;
    WGPUQuerySet queries{};
    if (gpu_timestamps) {
        auto q=WGPU_QUERY_SET_DESCRIPTOR_INIT;
        q.type=WGPUQueryType_Timestamp; q.count=samples*2;
        queries=wgpuDeviceCreateQuerySet(device,&q); assert(queries);
    }
    auto check=[&](unsigned slot) {
        constexpr auto bytes=std::uint64_t(W)*H*4;
        auto rb=buffer(device,bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
        auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=target.image;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=rb; to.layout.bytesPerRow=W*4; to.layout.rowsPerImage=H;
        const WGPUExtent3D size{W,H,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
        auto cmd=wgpuCommandEncoderFinish(encoder,nullptr); assert(cmd); wgpuQueueSubmit(queue,1,&cmd);
        std::atomic_int ready{};
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT; cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&ready;
        cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*) { *static_cast<std::atomic_int*>(p)=s==WGPUMapAsyncStatus_Success?1:-1; };
        wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,bytes,cb);
        while(!ready.load()) wgpuDevicePoll(device,true,nullptr);
        assert(ready.load()==1);
        const auto *pixels=static_cast<const Color *>(wgpuBufferGetConstMappedRange(rb,0,bytes)); assert(pixels);
        const auto left=8+slot*8;
        for(unsigned y=0;y<H;++y) for(unsigned x=0;x<W;++x) {
            const auto a=x%160,b=y%150,part=(y/150)*columns+x/160;
            const auto expected=a>=left && a<left+112 && b>=8 && b<136 ?
                colors[((a>=left+56)+2*(b>=72)+(part/8)%2)%4] : Color{0,0,0,255};
            assert(pixels[y*W+x]==expected);
        }
        wgpuBufferUnmap(rb); wgpuBufferRelease(rb); wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(encoder);
    };
    for(unsigned rep=0;rep<reps;++rep) {
        gpu::ScenePlayback playback(device,tick);
        assert(playback.configure(240));
        assert(playback.publish({1,1,0,layout,parts,poses[0]}));
        assert(playback.publish({2,1,tick,layout,parts,poses[1]}));
        wgpuDevicePoll(device,true,nullptr);
        for(unsigned slot=1;slot<=slots;++slot) {
            const auto begin=Clock::now();
            auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
            const auto index=static_cast<unsigned>(host.size())*2;
            if (queries && rep>=warmup) wgpuCommandEncoderWriteTimestamp(encoder,queries,index);
            assert(playback.record_intermediate(((4+slot)*1'000'000'000ll+239)/240,painter,encoder,layout,pass));
            if (queries && rep>=warmup) wgpuCommandEncoderWriteTimestamp(encoder,queries,index+1);
            auto cmd=wgpuCommandEncoderFinish(encoder,nullptr); assert(cmd);
            const auto fence=wgpuQueueSubmitForIndex(queue,1,&cmd);
            const auto submitted=Clock::now();
            wgpuDevicePoll(device,true,&fence);
            const auto end=Clock::now();
            if(rep>=warmup) {
                host.push_back(std::chrono::duration<double,std::milli>(submitted-begin).count());
                completed.push_back(std::chrono::duration<double,std::milli>(end-begin).count());
            }
            wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(encoder);
            if(!rep || rep+1==reps) check(slot);
        }
    }
    if (queries) {
        constexpr auto bytes=samples*2*sizeof(std::uint64_t);
        auto resolved=buffer(device,bytes,WGPUBufferUsage_QueryResolve|WGPUBufferUsage_CopySrc);
        auto rb=buffer(device,bytes,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
        wgpuCommandEncoderResolveQuerySet(enc,queries,0,samples*2,resolved,0);
        wgpuCommandEncoderCopyBufferToBuffer(enc,resolved,0,rb,0,bytes);
        auto cmd=wgpuCommandEncoderFinish(enc,nullptr); assert(cmd); wgpuQueueSubmit(queue,1,&cmd);
        std::atomic_int mapped{};
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT; cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
        cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*) { *static_cast<std::atomic_int*>(p)=s==WGPUMapAsyncStatus_Success?1:-1; };
        wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,bytes,cb);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *ts=static_cast<const std::uint64_t*>(wgpuBufferGetConstMappedRange(rb,0,bytes)); assert(ts);
        const auto ns=wgpuQueueGetTimestampPeriod(queue); assert(ns>0);
        for (unsigned i=0;i<samples*2;i+=2) {
            assert(ts[i+1]>ts[i]); gpu_time.push_back(double(ts[i+1]-ts[i])*ns/1e6);
        }
        wgpuBufferUnmap(rb); wgpuBufferRelease(rb); wgpuBufferRelease(resolved);
        wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc); wgpuQuerySetRelease(queries);
    }
    for(auto [name,times]:{std::pair{"encode-submit",&host},std::pair{"through-fence",&completed},std::pair{"GPU",&gpu_time}}) {
        if (times->empty()) continue;
        std::sort(times->begin(),times->end()); const auto n=times->size();
        const auto percentile=[&](unsigned p){ return (*times)[(n*p+99)/100-1]; };
        std::cout<<"QHD125 motion "<<name<<" n="<<n<<" p50="<<percentile(50)<<" p95="<<percentile(95)
                 <<" p99="<<percentile(99)<<" max="<<times->back()<<" ms over4="
                 <<(times->end()-std::upper_bound(times->begin(),times->end(),4.0))<<'\n';
    }
}
