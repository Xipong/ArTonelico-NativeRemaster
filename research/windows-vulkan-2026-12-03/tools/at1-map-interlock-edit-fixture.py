from pathlib import Path
import sys


root = Path(sys.argv[1])


def patch(path, old, new):
    file = root / path
    data = file.read_text(encoding="utf-8")
    if data.count(old) != 1:
        raise ValueError(f"{path}: expected one anchor {old!r}, got {data.count(old)}")
    file.write_text(data.replace(old, new), encoding="utf-8", newline="\n")


cpp = "upstream/runtime/runtime/src/render/gpu/hwdraw.cpp"
patch(cpp, "raster.alpha==pc_material::AlphaTest::at_least", "raster.alpha==pc_material::AlphaCompare::greater_equal")

path = "tests/rendering/materials/native_pc_materials_pixels.inc"
patch(path, """struct Pixels { std::vector<unsigned> color;std::vector<float> depth; };""",
      """struct Pixels { std::vector<unsigned> color;std::vector<float> depth;std::vector<unsigned> exact; };""")
patch(path, """Pixels read(At1HalEncoder encoder,At1HalTexture color,At1HalTexture depth,unsigned w=width,unsigned h=height) {
    const auto bytes=std::uint64_t(w)*h*4;
    const auto buffer=gpu::make_buffer(2*bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    const std::array textures{color,depth};
    for(unsigned i=0;i<2;++i) {
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
        if(i)from.aspect=At1HalTextureAspect_DepthOnly;""",
      """Pixels read(At1HalEncoder encoder,At1HalTexture color,At1HalTexture depth,
            unsigned w=width,unsigned h=height,At1HalTexture exact=nullptr) {
    const auto bytes=std::uint64_t(w)*h*4;
    const unsigned planes=exact ? 3 : 2;
    const auto buffer=gpu::make_buffer(planes*bytes,At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    const std::array textures{color,depth,exact};
    for(unsigned i=0;i<planes;++i) {
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
        if(i==1)from.aspect=At1HalTextureAspect_DepthOnly;""")
patch(path, """    std::vector<unsigned> words(w*h*2);
    need(read_replay_buffer(buffer,bytes*2,words.data()),"read PC RGBA and attachment depth");""",
      """    std::vector<unsigned> words(w*h*planes);
    need(read_replay_buffer(buffer,bytes*planes,words.data()),"read PC RGBA and attachment depth");""")
patch(path, """    for(unsigned i=0;i<w*h;++i)pixels.depth[i]=std::bit_cast<float>(words[w*h+i]);
    return pixels;""",
      """    for(unsigned i=0;i<w*h;++i)pixels.depth[i]=std::bit_cast<float>(words[w*h+i]);
    if(exact)pixels.exact.assign(words.begin()+2*w*h,words.end());
    return pixels;""")
patch(path, """void overlapping_coverage_pixels() {""", """void map_ordered_feedback() {
    struct LayerValue { unsigned color,z; };
    constexpr LayerValue layers[]{
        {0xc12525e0u,400},
        {0x3fca0473u,450}, // RGB update, no Z write
        {0x400082e7u,425}, // alpha exactly AREF
        {0xb4ffff00u,424}, // occluded in GEQUAL
        {0xd304d020u,425}, // later primitive at equal Z
    };
    const bool requested=ps2::os::env("AT1_VULKAN_MAP_INTERLOCK_QA")=="1";
    const auto interlock=g_gpu.map_ordered_pipeline;
    need(bool(interlock)==requested,"isolated fixture must engage requested interlock");
    for (const unsigned format:{PSMCT24,PSMCT32}) for (const unsigned zfmt:{PSMZ16,PSMZ16S}) {
        const auto render_map=[&](bool ordered) {
            initialize(format,width,height,zfmt);
            g_gpu.map_ordered_pipeline=ordered ? interlock : nullptr;
            Layer material;material.blend=Blend::over;
            material.alpha_test=true;material.alpha_fail=1;material.reference=64;
            auto item=recipe(material,format,0x514d,zfmt);
            auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
            const auto corner=geometry->vertices;
            geometry->count=3*std::size(layers);
            geometry->vertices.resize(geometry->count);
            for (unsigned primitive=0;primitive<std::size(layers);++primitive) for(unsigned i=0;i<3;++i) {
                auto &vertex=geometry->vertices[3*primitive+i];
                vertex=corner[i];
                vertex.local[2]=layers[primitive].z;
                const auto color=layers[primitive].color;
                vertex.extra={float(color&255u),float((color>>8)&255u),float((color>>16)&255u),float(color>>24)};
            }
            auto model=std::make_shared<scene_source::WorldModelState>();
            model->program=6;model->camera=model->normal=identity;
            model->clip={0,0,0,1000000};model->color={1,1,1,1};
            item.source.program=std::move(model); item.source.geometry=std::move(geometry);
            queue(item);
            hw::scene_prepare();
            const auto enc=at1HalBeginEncoding(g_device,nullptr);
            clear(enc,*SC.gen);
            // Model a target whose current integer plane cannot be replaced
            // by a hardware D32 compare in the ordinary effect path.
            SC.gen->depth_owner->exact_float_view=false;
            world_color_copies=world_depth_copies=world_raster_draws=0;
            measure_world=true;
            if (const auto compute=hw::scene_encode(enc,~0u,nullptr,nullptr)) {
                at1HalComputePassEnd(compute);at1HalComputePassRelease(compute);
            }
            measure_world=false;
            const unsigned expected_copies=ordered ? 0u : std::size(layers);
            if (world_color_copies!=expected_copies || world_depth_copies!=expected_copies ||
                world_raster_draws!=(ordered ? 1u : 2u*std::size(layers))) {
                std::cerr<<"map feedback copies RGB="<<world_color_copies<<" Z="<<world_depth_copies
                    <<" raster="<<world_raster_draws<<" ordered="<<ordered<<'\\n';
                throw std::runtime_error("map interlock must replace both copies and shade one whole mesh");
            }
            return read(enc,SC.gen->color,SC.gen->depth,width,height,SC.gen->depth_owner->integer);
        };
        const auto baseline=render_map(false);
        unsigned value=background,z=0;
        for (const auto layer:layers) {
            if (layer.z<z) continue;
            const unsigned alpha=layer.color>>24;
            unsigned result=format==PSMCT24 ? value&0xff000000u : alpha<<24;
            for (unsigned shift:{0u,8u,16u}) {
                const int source=(layer.color>>shift)&255u;
                const int destination=(value>>shift)&255u;
                result|=unsigned(std::clamp(destination+(((source-destination)*int(alpha))>>7),0,255))<<shift;
            }
            value=result;
            if(alpha>=64)z=layer.z;
        }
        constexpr unsigned at=12+8*width;
        need(baseline.exact[at]==z && baseline.depth[at]==float(z)*depth_unit && baseline.color[at]==value,
             "independent map oracle for signed RGB, FB_ONLY and masked GEQUAL");
        if (requested) {
            const auto actual=render_map(true);
            need(actual.color==baseline.color && actual.exact==baseline.exact,
                 "map interlock preserves every RGBA8 and raw integer depth bit");
            need(std::ranges::equal(actual.depth,baseline.depth,[](float a,float b) {
                return std::bit_cast<unsigned>(a)==std::bit_cast<unsigned>(b);
            }),"map interlock preserves every D32 bit");
        }
        std::cout<<"PASS modeled map signed overlap/FB_ONLY RGBA8 D32 R32, format="<<format
            <<" z="<<zfmt<<" interlock="<<requested<<" copies="<<(requested ? "5+5 to 0" : "5+5")<<'\\n';
    }
    g_gpu.map_ordered_pipeline=interlock;
}

void overlapping_coverage_pixels() {""")

patch("tests/rendering/presentation/native_motion_prefix_wgpu.cpp",
      """    if (argc == 2 && std::string_view(argv[1]) == "native-pc-materials") {""",
      """    if (argc == 2 && std::string_view(argv[1]) == "native-map-interlock") {
        hw::pc_material_test::map_ordered_feedback();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "native-pc-materials") {""")
patch("tests/rendering/presentation/run_native_motion_prefix_wgpu.py",
      """        if fixture == 'native-qmap-raster-depth':
""", """        if fixture == 'native-map-interlock':
            configs.append(('0', {'AT1_VULKAN_MAP_INTERLOCK_QA': '1'}))
        if fixture == 'native-qmap-raster-depth':
""")
patch("tools/windows_private_launch.ps1",
      '            "AT1_GPU_LIVE_TRACE_MS","AT1_RENDER_TAIL_TRACE","AT1_HITCH_HISTORY_MS","AT1_NATIVE_IO_TRACE","AT1_MOTION_PRESENT_TRACE",\n',
      '            "AT1_GPU_LIVE_TRACE_MS","AT1_RENDER_TAIL_TRACE","AT1_HITCH_HISTORY_MS","AT1_NATIVE_IO_TRACE","AT1_MOTION_PRESENT_TRACE",\n'
      '            "AT1_VULKAN_MAP_INTERLOCK_QA",\n')
