// Optional consumer for canvases captured by the real editable-dialogue AOT
// fixture. Reuses only the Vulkan device/context above; the scene projection,
// operation ordering, compute shader and readback are the production path.
void dialogue_canvas(Fixture &f,const at1::native_ui::Canvas &canvas,unsigned index) {
    using namespace live;
    scene_reset();
    SC.gen=make_gen(f.width,f.height,640,448);
    check(bool(SC.gen),"dialogue native attachment");
    SC.valid=true;SC.fbp=0;SC.fbw=10;SC.fpsm=1;
    Rect view;view.add(0,0,639,447);
    SC.color_pages=scene_pages(0,10,1,view);SC.depth_pages.reset();
    constexpr unsigned background=0x5d9f4c1e;
    std::vector<unsigned> initial(f.width*f.height,background);
    auto target=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;target.texture=SC.gen->color;
    auto rows=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=f.width*4;rows.rowsPerImage=f.height;
    const WGPUExtent3D size{f.width,f.height,1};
    wgpuQueueWriteTexture(f.gpu.queue,&target,initial.data(),initial.size()*4,&rows,&size);

    // Admit the actual unclobbered canvas through the real renderer bridge.
    // This is a controlled full-screen CT24 target, not a gameplay capture.
    ps2::gs::State state{};state.prmodecont=1;
    state.ctx[0].frame=0x10a0000;
    state.ctx[0].xyoffset=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<32);
    state.ctx[0].scissor=(639ull<<16)|(447ull<<48);
    native_ui_bridge::Target admitted;
    check(native_ui_bridge::admit(state,canvas,admitted),"captured dialogue bridge admission");
    scene_position(1);
    const auto clip=scene_canvas(admitted,canvas,0);
    check(clip.width && clip.height && LV.ops.size()==1 && LV.ops[0].after==1,
          "captured dialogue lost scene extent or ordering");
    std::array<unsigned,64> parameters{};
    const unsigned words[]{admitted.bp,admitted.bw,unsigned(canvas.x),unsigned(canvas.y),canvas.width,canvas.height,
        0,admitted.left,admitted.right,admitted.top,admitted.bottom,admitted.psm,canvas.raster_scale,
        0,canvas.width*canvas.height,canvas.width,unsigned(canvas.x),clip.logical_w,clip.logical_h,
        clip.x,clip.y,clip.width,clip.height,unsigned(clip.widescreen),0,clip.source_x,clip.source_y,
        unsigned(clip.logical_w!=0)};
    std::copy(std::begin(words),std::end(words),parameters.begin());
    const auto param=f.gpu.buffer(256,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst,parameters.data());
    const auto data=f.gpu.buffer(canvas.rgba.size()*4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst,canvas.rgba.data());
    const WGPUBuffer dummy[]{f.gpu.buffer(256,WGPUBufferUsage_Storage),f.gpu.buffer(256,WGPUBufferUsage_Storage),
                             f.gpu.buffer(256,WGPUBufferUsage_Storage)};
    const WGPUBuffer buffers[]{f.vram,f.tables,param,data,f.clut,dummy[0],dummy[1],dummy[2]};
    WGPUBindGroupEntry entries[8];
    for(unsigned i=0;i<8;++i) {
        entries[i]=WGPU_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;entries[i].buffer=buffers[i];
        entries[i].size=i==2?256:WGPU_WHOLE_SIZE;
    }
    auto bd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;bd.layout=f.layout;bd.entryCount=8;bd.entries=entries;
    const auto group=wgpuDeviceCreateBindGroup(f.gpu.device,&bd);
    const auto readback=f.gpu.buffer(std::size_t(f.pitch)*f.height*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    const auto encoder=wgpuDeviceCreateCommandEncoder(f.gpu.device,nullptr);
    check(!scene_encode(encoder,0,nullptr,group) && LV.cursor==0,"dialogue scene ran before source boundary");
    check(!scene_encode(encoder,1,nullptr,group) && LV.cursor==1,"dialogue scene was not consumed once");
    auto destination=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;destination.buffer=readback;
    destination.layout.bytesPerRow=f.pitch*4;destination.layout.rowsPerImage=f.height;
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&target,&destination,&size);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(f.gpu.queue,1,&commands);
    const auto actual=f.gpu.read(readback,std::size_t(f.pitch)*f.height*4);

    // Independent rational-area oracle: invert the authored 4:3/16:9 map at
    // every physical pixel edge, apply the original scissor at sample centers,
    // integrate captured four-density ink and apply signed GS /128 source-over.
    // No production clip/projection helper is
    // used here. A <=2 RGB LSB allowance covers f32 integration at half ties;
    // truly uncovered pixels and CT24 alpha must remain bit-identical.
    const std::int64_t d=canvas.raster_scale,denx=f.width*(f.wide?3:1),deny=f.height;
    const std::int64_t xstep=f.wide?2560:640,xoffset=f.wide?320LL*f.width:0;
    const auto area=std::uint64_t(d*d*xstep*448);
    unsigned changed=0,untouched=0,max_error=0;
    for(unsigned y=0;y<f.height;++y)for(unsigned x=0;x<f.width;++x) {
        const auto xlo=std::clamp(d*(x*xstep-xoffset-canvas.x*denx),std::int64_t(0),canvas.width*d*denx);
        const auto xhi=std::clamp(d*((x+1)*xstep-xoffset-canvas.x*denx),std::int64_t(0),canvas.width*d*denx);
        const auto ylo=std::clamp(d*(std::int64_t(y)*448-canvas.y*deny),std::int64_t(0),canvas.height*d*deny);
        const auto yhi=std::clamp(d*(std::int64_t(y+1)*448-canvas.y*deny),std::int64_t(0),canvas.height*d*deny);
        std::uint64_t alpha=0,rgb[3]{};
        const auto center_x=(2*std::int64_t(x)+1)*xstep-2*xoffset;
        const bool in_scissor=center_x>=0 && center_x<2*640*denx;
        if(in_scissor && xhi>xlo && yhi>ylo) {
            for(auto sy=ylo/deny;sy<(yhi+deny-1)/deny;++sy)for(auto sx=xlo/denx;sx<(xhi+denx-1)/denx;++sx) {
                const auto wx=std::min(xhi,(sx+1)*denx)-std::max(xlo,sx*denx);
                const auto wy=std::min(yhi,(sy+1)*deny)-std::max(ylo,sy*deny);
                const auto pixel=canvas.rgba[sy*canvas.width*d+sx];
                const auto weight=std::uint64_t(pixel>>24)*wx*wy;
                alpha+=weight;
                for(unsigned ch=0;ch<3;++ch)rgb[ch]+=((pixel>>(8*ch))&255u)*weight;
            }
        }
        const auto value=actual[y*f.pitch+x];
        check((value>>24)==(background>>24),"dialogue changed CT24 destination alpha");
        if(!alpha) {check(value==background,"dialogue escaped captured ink/clipping or wide gutters");++untouched;continue;}
        const auto a=unsigned((alpha+area/2)/area);
        for(unsigned ch=0;ch<3;++ch) {
            const int src=int((rgb[ch]+alpha/2)/alpha),dst=int((background>>(8*ch))&255u);
            const int expected=dst+((src-dst)*int(a)>>7);
            const auto error=unsigned(std::abs(int((value>>(8*ch))&255u)-expected));
            max_error=std::max(max_error,error);
            if(error>2) {
                std::cerr<<"dialogue mismatch canvas="<<index<<" at="<<x<<','<<y<<" channel="<<ch
                         <<" expected="<<expected<<" actual="<<((value>>(8*ch))&255u)<<'\n';
                throw std::runtime_error("captured dialogue mapping/blend mismatch");
            }
        }
        changed+=value!=background;
    }
    check(changed && untouched && !f.gpu.errors,"dialogue pixels missing or WGPU validation failed");
    std::cout<<"PASS editable dialogue canvas="<<index<<" source="<<canvas.x<<','<<canvas.y<<' '
             <<canvas.width<<'x'<<canvas.height<<" physical="<<f.width<<'x'<<f.height<<" wide="<<f.wide
             <<" checked="<<f.width*f.height<<" changed="<<changed<<" untouched="<<untouched
             <<" max_rgb_lsb="<<max_error<<'\n';
    scene_submitted();
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);wgpuBufferRelease(readback);
    wgpuBindGroupRelease(group);wgpuBufferRelease(param);wgpuBufferRelease(data);
    for(const auto buffer:dummy)wgpuBufferRelease(buffer);
}

void dialogue_canvases(Fixture &fixture,const char *path) {
    std::ifstream input(path,std::ios::binary);
    char magic[8]{};unsigned count{};
    input.read(magic,8);input.read(reinterpret_cast<char *>(&count),4);
    check(std::string_view(magic,8)==std::string_view("AT1DIA1\0",8) && count==3,"missing real dialogue captures");
    for(unsigned i=0;i<count;++i) {
        unsigned header[5]{};input.read(reinterpret_cast<char *>(header),sizeof header);
        check(header[0]<640 && header[1]<448 && header[2] && header[2]<=640 &&
              header[3] && header[3]<=448 && header[4]==4,"invalid dialogue capture bounds");
        at1::native_ui::Canvas canvas{int(header[0]),int(header[1]),header[2],header[3],{},header[4]};
        canvas.rgba.resize(std::size_t(canvas.width)*canvas.height*16);
        input.read(reinterpret_cast<char *>(canvas.rgba.data()),canvas.rgba.size()*4);
        check(bool(input) && at1::native_ui::valid(canvas),"incomplete dense dialogue capture");
        dialogue_canvas(fixture,canvas,i);
    }
    check(input.peek()==std::ifstream::traits_type::eof(),"trailing dialogue capture data");
}
