#include <source_location>

// Submit the typed source packets to the real GPU and read the target back.
namespace number_pixels {
using namespace ps2::renderer;
using namespace ps2::renderer::gpu;
namespace n=at1::battle_numbers;
namespace display=at1::display_resources;
using fixture::check;
std::uint64_t texture(unsigned psm=PSMT8,unsigned cld=1) {
    return (4ull<<14)|(std::uint64_t(psm)<<20)|(8ull<<26)|(7ull<<30)|(1ull<<34)|
        (std::uint64_t(cld)<<61);
}
std::uint32_t palette_color(unsigned index,unsigned revision=0) {
    return 0x323232u|((1+(index*13+revision*29)%128)<<24);
}
std::uint32_t atlas_pixel(unsigned x,unsigned y,unsigned revision=0) {
    const unsigned i=((y*256+x)*17+y*7)&255u;
    return palette_color((i&~24u)|((i&8u)<<1)|((i&16u)>>1),revision);
}
void publish_atlas(unsigned revision=0,unsigned psm=PSMT8,unsigned width=256) {
    std::vector<std::uint8_t> indices(width*128);
    for(unsigned i=0;i<indices.size();++i) indices[i]=std::uint8_t(i*17+i/width*7);
    std::array<std::uint8_t,1024> colors{};
    for(unsigned i=0;i<256;++i) {
        const auto color=palette_color(i,revision);
        for(unsigned j=0;j<4;++j) colors[i*4+j]=std::uint8_t(color>>(8*j));
    }
    publish_image({{n::texture_descriptor,0,0},width,128,psm,indices});
    publish_image({{n::texture_descriptor,1,revision},16,16,PSMCT32,colors});
}
n::Sprite sprite(n::Glyph g,int x,int y) {
    const auto uv=[](unsigned u,unsigned v){return std::uint64_t(u*16+8)|(std::uint64_t(v*16+8)<<16);};
    const auto xyz=[](int a,int b){return std::uint64_t(unsigned(a+1728*16))|(std::uint64_t(unsigned(b+1824*16))<<16);};
    return {uv(g.u,g.v),xyz(x,y),uv(g.u+g.width,g.v+g.height),xyz(x+int(g.width*16),y+int(g.height*16))};
}
n::Draw draw(unsigned bank=0,bool burst=false,unsigned psm=PSMT8,bool overhang=false) {
    n::Draw result;result.frame=input_source_frame();result.epoch=7;result.wide=true;
    result.source_owner=0x00adeae0;
    result.texture={texture(psm),{n::texture_descriptor,0,0},
        {{n::texture_descriptor,1,bank},0,256,0,0,ps2::scene_source::PaletteSource::Order::index8}};
    const n::PercentAnchor placement{{505*16,629*16,175*16},result.frame,7};
    result.row=burst?*n::percentage({*n::format(overhang?2080:2520),(overhang?562:485)*16,156*16,16},placement):
        *n::pair({*n::format(1926),100*16,40*16,16},{*n::format(2617),145*16,40*16,16});
    if(overhang) result.party={1,result.frame,7,{2304,1440,2304,1440,1}};
    result.run_count=burst?2:3;
    unsigned position=0;
    for(unsigned i=0;i<result.run_count;++i) {
        auto &r=result.runs[i];r.tex0=texture(psm);r.numeric=burst?i==1:i!=1;
        r.count=r.numeric?(i==2?result.row.maximum.number.size:result.row.current.number.size):1;
        r.rgbaq=r.numeric?0xffffffff80808080ull:0x3f80000080808080ull;
        for(unsigned j=0;j<r.count;++j,++position) {
            const auto at=result.row.storage_position(position);
            r.sprites[j]=sprite(n::glyph(result.row.kind,result.row.scalar(at)),result.row.x(at),result.row.current.y);
        }
    }
    return result;
}
State state(const at1::display_resources::Lease &lease) {
    State s{};s.colclamp=1;
    auto &c=s.ctx[0];c.frame=10ull<<16|1ull<<24;c.xyoffset=1728*16ull|(1824*16ull<<32);
    c.native_color=lease->colors[1].value;c.native_depth=lease->depth.value;c.native_width=640;c.native_height=448;
    c.scissor=639ull<<16|447ull<<48;c.alpha=0x44;c.zbuf=1ull<<32;c.test=0x30000;
    return s;
}
constexpr unsigned width=640,height=448;
constexpr std::uint32_t clear_color=0x80fff0e0;
using Pixels=std::vector<std::uint32_t>;

Pixels read(const State &s,unsigned physical_width=width) {
    static std::uint64_t frame=0;
    ++frame;
    // A numeric canvas is a timed layer. Select and publish its source before
    // reading the composited pixels for this frame.
    flush_all();
    hw::scene_picture({s.ctx[0].native_color,width,height,frame},true);
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto seal=hw::scene_seal_texture();
    check(bool(seal),"number display seal");
    flush();
    wait_idle();
    check(bool(hw::take_visual_scene(frame,authored_scene::layout.load(),std::int64_t(frame)*16'666'666)),
          "number scanout did not publish its visual timeline");
    const auto surface=hw::scene_read_color(s.ctx[0].native_color);
    Pixels pixels;
    check(surface && surface.width==physical_width && surface.height==height &&
          read_native_surface_pixels(surface.color,physical_width,height,At1HalTextureAspect_All,pixels),
          "cannot read battle-number surface");
    return pixels;
}

struct Cell {unsigned left,u,v,w,h;};

// Independently authored atlas coordinates of 1926/2617 and 2520%.
constexpr Cell stats[]={{0,192,58,9,13},{9,201,71,9,13},{18,201,58,9,13},{27,237,58,9,13},
    {37,210,71,9,14},{45,201,58,9,13},{54,237,58,9,13},{63,192,58,9,13},{72,183,71,9,13}};
constexpr Cell burst[]={{0,38,0,19,22},{19,95,0,19,22},{38,38,0,19,22},
    {57,0,0,19,22},{77,190,0,21,22}};

void compare(const Pixels &before,const Pixels &actual,unsigned left,unsigned top,
             std::span<const Cell> cells,unsigned opacity=128,unsigned bank=0,unsigned x_scale=1,unsigned x_offset=0) {
    std::vector<unsigned> coverage(width*height);
    for(const auto &g:cells)for(unsigned y=0;y<g.h;++y)for(unsigned x=0;x<g.w;++x) {
        const auto a=atlas_pixel(g.u+x,g.v+y,bank)>>24;
        auto &dst=coverage[(top+y)*width+left+g.left+x];
        dst+=a-(dst*a+64)/128;
    }
    const auto physical_width=unsigned(actual.size()/height);
    for(unsigned i=0;i<actual.size();++i) {
        const unsigned x=i%physical_width,y=i/physical_width;
        auto expected=before[i];
        const unsigned a=x<x_offset || x>=x_offset+width*x_scale ? 0 :
            coverage[y*width+(x-x_offset)/x_scale]*opacity/128;
        for(unsigned shift:{0u,8u,16u}) {
            const auto original=(before[i]>>shift)&255;
            const auto out=(original*(128-a)+50*a)/128;
            expected=(expected&~(255u<<shift))|(out<<shift);
        }
        if(actual[i]!=expected)
            throw std::runtime_error("battle number pixel "+std::to_string(x)+","+std::to_string(y)+
                " expected="+std::to_string(expected)+" got="+std::to_string(actual[i]));
    }
}

void verify() {
    at1::hud_source::enabled=true;at1::hud_source::epoch=7;
    native_scene_extent(width,height,width,height,false);
    display::Owner owner;
    const auto lease=owner.initialize(0xade9c0,1,
        {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},{width,height,true,false});
    const auto s=state(lease);
    const auto clear=[&] {publish_display(owner.turn(1,{true,clear_color,0},true));};
    clear();
    const auto background=read(s);
    check(std::all_of(background.begin(),background.end(),[](auto p){return (p&0xffffff)==(clear_color&0xffffff);}),
          "battle number clear color changed");

    const auto accept=[&](const State &st,const n::Draw &d) {
        const char *reason{};
        if(!draw_battle_numbers(st,d,&reason))throw std::runtime_error(reason?reason:"number draw refused");
    };
    const auto refuse=[&](const State &st,const n::Draw &d,std::source_location where=std::source_location::current()) {
        const char *reason{};
        if(draw_battle_numbers(st,d,&reason) || !reason)
            throw std::runtime_error("expected refusal at battle_number_pixels.inc line "+std::to_string(where.line()));
    };

    publish_atlas();
    const auto good=draw();
    auto alternate=s;alternate.ctx[0].alpha=0;
    accept(alternate,good);
    const auto first=read(s);
    compare(background,first,100,40,stats);

    auto faded=good;
    for(auto &run:faded.runs)run.rgbaq=run.numeric?0x60808080ull:0x3f80000060808080ull;
    clear();accept(s,faded);compare(background,read(s),100,40,stats,96);
    faded.runs[0].rgbaq|=0xffffffff00000000ull;
    refuse(s,faded);

    const auto percentage=draw(0,true);
    refuse(alternate,percentage);
    clear();accept(s,percentage);compare(background,read(s),485,156,burst);
    publish_atlas(1);
    clear();accept(s,draw(1));compare(background,read(s),100,40,stats,128,1);
    clear();accept(s,good);
    retire_images(n::texture_descriptor);
    check(read(s)==first,"retiring the atlas changed the already submitted HP/MP pixels");
    refuse(s,good);
    publish_atlas(0,PSMT8,128);refuse(s,good);
    publish_atlas(0,PSMT8H);
    clear();accept(s,draw(0,false,PSMT8H));check(read(s)==first,"T8H atlas changed HP/MP pixels");
    publish_atlas();
    auto retained=good;
    retained.texture.tex0&=~(7ull<<61);
    for(auto &run:retained.runs)run.tex0=retained.texture.tex0;
    clear();accept(s,retained);check(read(s)==first,"latched palette changed HP/MP pixels");

    const auto reject_draw=[&](auto change,std::source_location where=std::source_location::current()){auto bad=good;change(bad);refuse(s,bad,where);};
    reject_draw([](auto &d){d.texture.image={};});
    reject_draw([](auto &d){++d.texture.palette.image.bank;});
    reject_draw([](auto &d){++d.frame;});reject_draw([](auto &d){++d.epoch;});
    reject_draw([](auto &d){d.row.current.number.size=0;});
    reject_draw([](auto &d){d.row.current.number.size=99;});
    reject_draw([](auto &d){d.row.current.number.chars[0]='x';});
    reject_draw([](auto &d){d.row.current.step=12;});reject_draw([](auto &d){++d.row.current.x;});
    reject_draw([](auto &d){d.run_count=4;});reject_draw([](auto &d){++d.runs[0].count;});
    reject_draw([](auto &d){d.runs[1].numeric=true;});reject_draw([](auto &d){d.runs[0].rgbaq^=1ull<<32;});
    reject_draw([](auto &d){d.runs[0].rgbaq=std::uint32_t(d.runs[0].rgbaq);});
    reject_draw([](auto &d){d.runs[1].rgbaq^=1;});reject_draw([](auto &d){++d.runs[2].tex0;});
    reject_draw([](auto &d){++d.runs[0].sprites[0].uv0;});
    reject_draw([](auto &d){d.runs[1].sprites[0].xyz0|=1ull<<32;});
    const auto reject_state=[&](auto change,std::source_location where=std::source_location::current()){auto bad=s;change(bad);refuse(bad,good,where);};
    reject_state([](auto &v){v.dthe=1;});reject_state([](auto &v){v.colclamp=0;});
    reject_state([](auto &v){v.ctx[0].clamp=1;});reject_state([](auto &v){v.ctx[0].tex1=0x20;});
    reject_state([](auto &v){v.ctx[0].frame^=1ull<<24;});reject_state([](auto &v){v.ctx[0].zbuf=0;});
    reject_state([](auto &v){v.ctx[0].native_color=0;});reject_state([](auto &v){v.ctx[0].native_width=0;});
    reject_state([](auto &v){v.ctx[0].native_height=0;});reject_state([](auto &v){v.ctx[0].native_width=180;});
    reject_state([](auto &v){v.ctx[0].native_height=53;});
    reject_state([](auto &v){v.ctx[0].native_color=0xbadc001;});
    {
        auto pending=fixture::pair(500,100,520,112,500,520);
        at1::hud_source::Scope active(&pending);
        refuse(s,good);
    }
    check(read(s)==first,"refused battle numbers changed an accepted target");

    // With a 2560-column 16:9 target each authored horizontal pixel occupies
    // exactly three columns, with the classic chart starting at column 320.
    // Keep Y at 1:1 to verify the dock position and each atlas sample exactly.
    constexpr unsigned wide_width=2560;
    native_scene_extent(wide_width,height,width,height,true);
    const auto ws=state(owner.initialize(0xade9c0,2,
        {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},{width,height,true,false}));
    clear();
    const auto wide_background=read(ws,wide_width);
    accept(ws,percentage);
    compare(wide_background,read(ws,wide_width),531,151,burst,128,0,3,320);
    auto stale=percentage;
    ++stale.row.placement.epoch;
    clear();accept(ws,stale);
    const auto unmoved=read(ws,wide_width);
    compare(wide_background,unmoved,485,156,burst,128,0,3,320);
    auto classic=percentage;
    classic.wide=false;
    clear();accept(ws,classic);
    check(read(ws,wide_width)==unmoved,"classic Burst moved to the wide dock");

    auto overhang=draw(0,true,PSMT8,true);
    constexpr Cell overhang_cells[]={{0,38,0,19,22},{19,0,0,19,22},{38,152,0,19,22},
        {57,0,0,19,22},{77,190,0,21,22}};
    clear();accept(ws,overhang);
    const auto docked=read(ws,wide_width);
    compare(wide_background,docked,531,151,overhang_cells,128,0,3,320);
    overhang.party={};
    refuse(ws,overhang);
    check(read(ws,wide_width)==docked,"unauthored Burst modified the dock");
}
}
