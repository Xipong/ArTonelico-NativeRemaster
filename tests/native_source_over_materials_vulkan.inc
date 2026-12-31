// Native image sampling followed by independent signed source-over arithmetic.
namespace ps2::renderer::gpu {
namespace {
void native_source_over_materials() {
    constexpr std::uint64_t image_id=at1_tim2_transfer::kNativeSourceBit|0xf41001u;
    constexpr std::uint64_t palette_id=at1_tim2_transfer::kNativeSourceBit|0xf41002u;
    std::vector<std::uint8_t> indices(128*128);
    for(unsigned y=0;y<128;++y)for(unsigned x=0;x<128;++x)indices[y*128+x]=(x/4+y/4*9)&255u;
    std::array<std::uint16_t,256> entries{};
    for(unsigned i=1;i<256;++i)if(i%7) {
        const auto at=(i&~24u)|((i&8u)<<1)|((i&16u)>>1);
        entries[at]=(i&1?0x8000u:0u)|((i*3&31u)<<10)|((i*7&31u)<<5)|(i*11&31u);
    }
    publish_image({{image_id,0,0},128,128,PSMT8,indices});
    publish_image({{palette_id,1,0},16,16,PSMCT16,
        {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
    const scene_source::PaletteSource palette{{palette_id,1,0},0,256,0,0,scene_source::PaletteSource::Order::index8};
    struct Case {unsigned w,h;bool wide,clip;unsigned alpha;bool reverse=false;};
    constexpr Case cases[]{{640,448,false,false,143},{2560,1440,true,false,143},
                           {1365,767,true,true,143},{1365,767,true,true,128},
                           {1365,767,true,true,128,true}};
    const unsigned xyuv[2][8]{{32384,32472,33216,33400,17,865,577,1489},
                              {32512,32536,33088,33112,1,385,385,769}};
    for(const auto scenario:cases) {
        std::array<std::vector<unsigned>,3> outputs;
        for(int mode=-1;mode<2;++mode) {
            seal_reset();hw::scene_extent(scenario.w,scenario.h,640,448,scenario.wide);
            auto st=state(0,mode<0?PSMCT24:PSMCT32,640,448);
            auto &c=st.ctx[0];st.texa=0x8000008080ull;
            c.frame=(10ull<<16)|(mode<0?1ull<<24:0ull);c.zbuf=0x10a000118ull;
            initialize_fixture_target(st);
            std::array<hw::SceneMaterial,2> materials{};materials[0].raster.words=compiled_material(st,6).setup;
            c.tex0=0x20158705dd30afc0ull;c.tex1=0x60;c.alpha=0x8000000044ull;c.test=0x30000;
            if(scenario.clip)c.scissor=304ull|(330ull<<16)|(198ull<<32)|(240ull<<48);
            materials[1].raster.words=compiled_material(st,mode<0?0x176:0x136).setup;
            materials[1].image=bind_native_image(materials[1].raster.data(),0,{image_id,0,0},palette);
            std::array<hw::ScenePrimitive,3> primitives{};
            auto &background=primitives[0];
            background.geometry=scenario.reverse ? hw::ScenePrimitive::Rectangle{{640,448},{-640,-448}}
                                                 : hw::ScenePrimitive::Rectangle{{0,0},{640,448}};
            background.fog[1]=255;
            background.rgba[1]=mode<0?0x009f4c1eu:0u;
            background.stq[1][2]=1.f;
            for(unsigned slot=1;slot<=(mode<0?2u:1u);++slot) {
                const auto &p=xyuv[mode<0?slot-1:mode];
                auto &sprite=primitives[slot];
                sprite.material=1;
                sprite.geometry=hw::ScenePrimitive::Rectangle{
                    {(p[0]-27648)/16.f,(p[1]-29184)/16.f},{(p[2]-p[0])/16.f,(p[3]-p[1])/16.f}};
                sprite.fog[1]=255;
                sprite.rgba[1]=(scenario.alpha<<24)|0x808080u;
                sprite.stq[0]={float(p[4]),float(p[5]),0.f};
                sprite.stq[1]={float(p[6]),float(p[7]),1.f};
                sprite.depth=16777215;
            }
            hw::SceneBatch batch{};batch.primitives=std::span(primitives).first(mode<0?3:2);
            batch.materials=materials;batch.width=640;batch.height=448;batch.color_format=materials[0].raster.words[3];
            batch.depth_format=materials[0].raster.words[6];batch.maxx=639;batch.maxy=447;
            batch.color_resource=fixture_color;batch.depth_resource=fixture_depth;
            hw::scene_batch(batch,false);
            need(hw::scene_picture({fixture_color,640,448,8000},true).width==scenario.w,"select source-over native color");
            const auto image=seal_pixels();need(bool(image),"seal source-over color");seal_submit();
            outputs[mode+1]=seal_read(image);
        }
        unsigned overlap=0;bool full_alpha=false;
        const auto stride=(scenario.w+63u)&~63u;
        for(unsigned y=0;y<scenario.h;++y)for(unsigned x=0;x<scenario.w;++x) {
            const auto i=y*stride+x,a=outputs[1][i],b=outputs[2][i];
            overlap+=bool(a>>24)&&bool(b>>24);
            full_alpha|=(a>>24)==scenario.alpha || (b>>24)==scenario.alpha;
            std::array<int,3> destination{30,76,159};
            for(const auto source:{a,b})for(unsigned lane=0;lane<3;++lane) {
                const int delta=(int((source>>(lane*8))&255u)-destination[lane])*int(source>>24);
                destination[lane]=std::clamp(destination[lane]+(delta>=0?delta/128:-((-delta+127)/128)),0,255);
            }
            const auto expected=unsigned(destination[0])|(unsigned(destination[1])<<8)|(unsigned(destination[2])<<16);
            need(outputs[0][i]==expected,"native source-over differs from independent signed blend oracle");
        }
        need(overlap>300 && full_alpha,"source-over oracle did not observe overlap and the full source factor");
    }
    std::cout<<"PASS native source-over: T8/CT16 palette, signed alpha above 128, overlapping UVs, wide projection and clipping\n";
}
void native_destination_materials() {
    constexpr unsigned logical_w=640,logical_h=448;
    for(bool wide:{false,true}) {
        const unsigned w=wide?1365:640,h=wide?767:448;
        seal_reset();hw::scene_extent(w,h,logical_w,logical_h,wide);
        auto state=ps2::renderer::gpu::state(0,PSMCT32,logical_w,logical_h);
        state.ctx[0].frame=10ull<<16;initialize_fixture_target(state);
        std::array<hw::SceneMaterial,5> materials{};
        materials[0].raster.words=compiled_material(state,6).setup;
        for (auto &material : std::span(materials).subspan(1)) material.raster=materials[0].raster;
        auto &blend=materials[1].raster.words;blend[0]|=8;blend[7]=0x54u<<12;
        auto &masked=materials[2].raster.words;masked[0]|=128|256;masked[4]=0x0f;
        auto &date=materials[3].raster.words;date[0]|=128|256;
        auto &wrap=materials[4].raster.words;wrap[0]=(wrap[0]|8)&~2048u;wrap[7]=0x68u<<12;wrap[9]=255;
        std::array<hw::ScenePrimitive,5> primitives{};
        const auto sprite=[&](unsigned slot,float x,float y,float sw,float sh,unsigned rgba) {
            auto &shape=primitives[slot];
            shape.material=slot;
            shape.geometry=hw::ScenePrimitive::Rectangle{{x,y},{sw,sh}};
            shape.fog[1]=255;
            shape.rgba[1]=rgba;
        };
        sprite(0,0,0,640,448,0x40906020u);
        auto &triangle=primitives[1];
        triangle.material=1;
        using XY=hw::ScenePrimitive::XY;
        triangle.geometry=hw::ScenePrimitive::Triangle{{XY{100,100},XY{500,100},XY{320,400}}};
        triangle.fog.fill(255);
        triangle.rgba.fill(0xc02080c0u);
        sprite(2,270,190,110,80,0x2045a7dbu);sprite(3,270,190,110,80,0xff112233u);
        sprite(4,300,210,40,40,0x80808080u);
        hw::SceneBatch batch{};batch.primitives=primitives;
        batch.materials=materials;batch.width=640;batch.height=448;batch.color_format=0;batch.depth_format=materials[0].raster.words[6];batch.maxx=639;batch.maxy=447;
        batch.color_resource=fixture_color;batch.depth_resource=fixture_depth;
        hw::scene_batch(batch,false);
        need(hw::scene_picture({fixture_color,logical_w,logical_h,8001},true).width==w,"select destination material color");
        const auto image=seal_pixels();need(bool(image),"seal destination material color");seal_submit();
        const auto pixels=seal_read(image);const auto stride=(w+63u)&~63u;
        const auto sample=[&](unsigned x,unsigned y,unsigned expected) {
            const auto px=unsigned(at1::camera::project_x(x,logical_w,wide?.75f:1.f)*w/logical_w);
            const auto py=y*h/logical_h;
            need(pixels[py*stride+px]==expected,"destination alpha, bit mask, DATE or color wrap changed");
        };
        sample(30,30,0x40906020u);sample(220,140,0xc0587070u);
        sample(280,200,0x2045a7d0u);sample(320,230,0x8044a6cfu);
    }
    std::cout<<"PASS native destination materials: alpha blend, per-bit preservation, DATE and wrapping color\n";
}
}
}
