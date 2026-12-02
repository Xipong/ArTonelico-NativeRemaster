#include "at1_enemy_name_captions.hpp"
#include "at1_battle_hud.hpp"
#include "at1_scene_visibility.hpp"
#include "at1_texture_labels.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO read"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected IO write"); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
}

#include "enemy-caption-source.inc"

namespace {
using namespace ps2;
namespace enemy=at1::enemy_name_captions;
constexpr unsigned sp=0x1f00000, context=0x1600000, record=0x1700000, position=0x1800000;
constexpr unsigned original_name_return=0x304964;

void check(bool condition,const char *why) {
    if (!condition) throw std::runtime_error(why);
}

struct ImageWitness {
    unsigned uploads{};
    bool ink{};
};
std::array<ImageWitness,enemy::captions.size()> images;

bool observe_upload(Cpu &,unsigned,const at1_tim2_transfer::Upload &value) {
    const auto index=value.source.object&0xffffu;
    check(index<images.size() && value.source.object==(enemy::image_owner|index) &&
          value.source.part==0 && value.source.bank==0 && value.format==0 && value.valid(),
          "enemy caption publishes a native CT32 image");
    check(std::has_single_bit(value.width) && std::has_single_bit(value.height),"caption image extent");
    auto &image=images[index];
    ++image.uploads;
    for (std::size_t offset=0;offset<value.pixels.size();offset+=4)
        if (value.pixels[offset]==241 && value.pixels[offset+1]==241 &&
            value.pixels[offset+2]==254 && value.pixels[offset+3]==128) image.ink=true;
    return true;
}

void select(unsigned index,unsigned letter,int logical_x=200,int logical_y=130) {
    Cpu cpu{};
    cpu.r[2].d[0]=record;
    cpu.r[16].d[0]=position;
    cpu.r[19].d[0]=enemy::list;
    cpu.r[21].d[0]=context;
    st16(record+40,std::uint16_t(index));
    st16(record+32768+3112,std::uint16_t(letter));
    st16(position,std::uint16_t(logical_x));
    st16(position+2,std::uint16_t(logical_y));
    incoming_enemy_name(cpu);
    check(cpu.r[4].w[0]==context && cpu.r[5].w[0]==enemy::list && cpu.r[6].sd[0]==logical_x &&
          cpu.r[7].sd[0]==logical_y && cpu.r[31].w[0]==original_name_return,"retail list arguments");
    check(ld16(enemy::name_widget+8)==index && ld16(enemy::letter_widget+8)==letter &&
          ld16(enemy::letter_widget+4)==ld16(enemy::name_widget+4)+enemy::captions[index].width,
          "retail actor selection or suffix position changed");
}

struct SourceDraw { Cpu cpu; screen_source::Draw draw; };

SourceDraw completed(unsigned widget,unsigned psm,unsigned opacity=128) {
    const auto index=ld16(widget+8);
    const auto sprite=ld32(widget)+index*20;
    const unsigned texture=ld16(sprite);
    st64(sp+40,widget); st64(sp+48,0x114a70); st64(sp+80,0x118b90);
    st64(sp+2312,0x1163f4); st64(sp+2352,0x11907c); st64(sp+2368,original_name_return);
    st32(0x56e288,0x3f800000); st32(0x56e28c,0x3f800000);
    const unsigned rgba=(opacity<<24)|0x808080u;
    st64(0xa7a778,0x3f80000000000000ull|rgba);
    Cpu c{};
    c.r[16].d[0]=context; c.r[17].d[0]=sprite; c.r[18].d[0]=texture;
    c.r[22].d[0]=(1728+std::int16_t(ld16(position)))*16;
    c.r[30].d[0]=(1824+std::int16_t(ld16(position+2)))*16;
    c.r[23].d[0]=context; c.r[28].d[0]=at1_texture_label_binding.global_pointer; c.r[29].d[0]=sp;
    const auto x=unsigned(c.r[22].sd[0]+std::int16_t(ld16(widget+4))*16);
    const auto y=unsigned(c.r[30].sd[0]+std::int16_t(ld16(widget+6))*16);
    screen_source::Draw draw;
    draw.count=2; draw.textured=draw.blend=true; draw.texture.image={0xadeae0u+texture*320u,0,0};
    draw.texture.tex0=(std::uint64_t(psm)<<20)|(8ull<<26)|(8ull<<30);
    draw.vertices[0]={x,y,1,rgba,unsigned(ld16(sprite+2))*16+8,unsigned(ld16(sprite+4))*16+8};
    draw.vertices[1]={x+ld16(sprite+10)*16,y+ld16(sprite+12)*16,1,rgba,
                      unsigned(ld16(sprite+6))*16+24,unsigned(ld16(sprite+8))*16+24};
    return {c,std::move(draw)};
}

bool paint(SourceDraw &source) {
    const auto before=source.cpu;
    const auto accepted=at1_texture_labels::draw_source(source.cpu,at1_texture_label_binding,source.draw);
    check(!std::memcmp(&before,&source.cpu,sizeof before),"caption changed source CPU");
    return accepted;
}

void wide_fringe(int actor_x,unsigned letter_index) {
    constexpr unsigned name_index=44; // uses an expanded translated row
    select(name_index,letter_index,actor_x);
    auto name=completed(enemy::name_widget,0x14);
    const auto a=name.draw.vertices.front(),z=name.draw.vertices[1];
    check(paint(name) && name.draw.paint && name.draw.paint->bounds,"fringe name admission");
    auto suffix=completed(enemy::letter_widget,0x14);
    check(paint(suffix),"fringe suffix admission");
    const auto &bounds=*name.draw.paint->bounds;
    check(bounds[0]==a.x && bounds[1]==a.y && bounds[3]==z.y && bounds[2]>=z.x &&
          suffix.draw.vertices.front().x==bounds[2],"fringe name and suffix share source position");
    for (const auto &side: {std::pair{bounds[0],bounds[2]},
                          std::pair{suffix.draw.vertices[0].x,suffix.draw.vertices[1].x}}) {
        check(!at1_scene_visibility::horizontal(side.first,side.second,false,at1::camera::classic_x_scale) &&
              at1_scene_visibility::horizontal(side.first,side.second),"label lies in the added raster width");
    }
    check(images[name_index].uploads==1,"caption image reused across placements");
}

void harmonics() {
    using ps2::at1_battle_hud::submit_harmonics;
    constexpr unsigned first=0x4a28f8, last=0x4a2bc8;
    const auto test_aspect=[&](float scale) {
        at1::camera::publish_x_scale(scale);
        unsigned rows=0, caps=0;
        for(unsigned descriptor=first;descriptor<=last;descriptor+=48) {
            std::memset(g_ram+sp,0,2464);
            Cpu c{}; c.r[29].w[0]=sp;
            const auto sprite=ld32(descriptor);
            const auto mode=ld16(descriptor+12);
            unsigned list=sp+2320;
            st32(sp+40,descriptor);
            if(mode==0) { st64(sp+48,0x114a70);st64(sp+80,0x118b90); }
            if(mode==3) {
                st64(sp+88,0x11477c);st64(sp+128,0x1147c8);st64(sp+160,0x1167ec);
                st32(sp+56,descriptor);list=sp+2400;
            }
            if(mode==5) { st64(sp+64,0x116940);st64(sp+2296,0x1163f4);list=sp+2304; }
            st64(list+32,0x11907c);st64(list+48,0x2f41b8);
            screen_source::Draw draw;
            draw.count=2;draw.textured=draw.blend=true;
            const auto atlas_width=ld16(sprite)==783 ? 256u : 128u;
            draw.texture.tex0=std::uint64_t(std::countr_zero(atlas_width))<<26;
            draw.texture.image={0xadeae0u+ld16(sprite)*320u,0,0};
            const auto x=(1728u+ld16(descriptor+4))*16, y=(1824u+ld16(descriptor+6))*16;
            const auto width=mode==5?ld32(descriptor+16):ld16(sprite+10);
            const auto height=mode==5?ld32(descriptor+20):ld16(sprite+12);
            const auto u=ld16(sprite+2)*16u+8, v=ld16(sprite+4)*16u+8;
            draw.vertices[0]={x,y,1,0x80808080u,u,v};
            draw.vertices[1]={x+width*16,y+height*16,1,0x80808080u,u+ld16(sprite+10)*16,v+ld16(sprite+12)*16};
            if(mode==3) {
                draw.vertices[0].u=(ld16(sprite+6)+atlas_width)*16u+8u;
                draw.vertices[1].u=(ld16(sprite+2)+atlas_width)*16u-8u;
            }
            std::vector<screen_source::Draw> parts;
            const auto publish=[&](Cpu &,const screen_source::Draw &part){parts.push_back(part);};
            const bool handled=submit_harmonics(c,draw,publish);
            if(scale==1.f) {
                check(!handled && parts.empty(),"4:3 keeps the authored Harmonics draw");
                continue;
            }
            check(handled && !parts.empty(),"retail Harmonics row reaches wide draw");
            ++rows;
            check(parts.front().vertices[0].u==draw.vertices[0].u &&
                  parts.back().vertices[1].u==draw.vertices[1].u,"full atlas interval retained");
            for(unsigned i=0;i<parts.size();++i) {
                const auto &part=parts[i];
                const auto period=mode==3 ? atlas_width : 0u;
                check(part.sample_u[0]==period+ld16(sprite+2) && part.sample_u[1]==period+ld16(sprite+6)+1,
                      "linear taps retain the complete atlas tile and its original repeat period");
                check(part.vertices[0].x<part.vertices[1].x && part.vertices[0].y==y &&
                      part.vertices[1].y==draw.vertices[1].y && part.texture.image==draw.texture.image &&
                      part.vertices[0].rgba==draw.vertices[0].rgba,"only native horizontal placement changes");
                if(i) check(parts[i-1].vertices[1].x==part.vertices[0].x &&
                            parts[i-1].vertices[1].u==part.vertices[0].u,"no gaps at the styled cap seam");
            }
            if(descriptor==0x4a2988 || descriptor==last) {
                check(parts.size()==2,"frame sprite splits exactly at the decorative cap");
                const auto &cap=descriptor==last?parts.back():parts.front();
                check(cap.vertices[1].x-cap.vertices[0].x==96*16,"ornament keeps its authored width");
                if(descriptor==last) check(at1_scene_visibility::x64(cap.vertices[1].x,scale)>=640*64,
                                          "ornament reaches the right raster edge");
                else check(at1_scene_visibility::x64(cap.vertices[0].x,scale)<=0,
                           "ornament reaches the left raster edge");
                ++caps;
            }
            parts.clear();st64(list+48,0x2f41bc);
            check(!submit_harmonics(c,draw,publish) && parts.empty(),"foreign UI tail not transformed");
        }
        if(scale<1.f)check(rows==16 && caps==2,"complete Harmonics list coverage");
    };
    test_aspect(1.f);test_aspect(0.75f);test_aspect(5.f/6.f);
    at1::camera::publish_x_scale(0.75f);
}

void run(bool localized) {
    at1_tim2_transfer::submit.store(observe_upload);
    if(localized)harmonics();
    unsigned translated=0,expanded=0,stock=0,aliases=0;
    std::array<unsigned,5> sheets{};
    for (unsigned index=0;index<enemy::captions.size();++index) {
        const auto &row=enemy::captions[index];
        check(enemy::same_sprite(enemy::sprites+index*20,row),"retail enemy sprite bytes");
        const auto expects=localized && !row.text.empty();
        constexpr unsigned psms[]={0x14,0x24,0x2c};
        select(index,index%4);
        auto name=completed(enemy::name_widget,psms[index%3]);
        if (index&1) st64(sp+2368,0x32b504); // The alternate presenter owns the same list.
        if (paint(name) != expects || bool(name.draw.paint) != expects)
            throw std::runtime_error("enemy caption admission for source row " + std::to_string(index));
        auto suffix=completed(enemy::letter_widget,psms[index%3]);
        if (index&1) st64(sp+2368,0x32b504);
        const auto old=suffix.draw.vertices[0].x;
        check(paint(suffix)==expects && !suffix.draw.paint && !suffix.draw.canvas,"enemy suffix admission");
        if (!expects) {
            check(suffix.draw.vertices[0].x==old,"stock suffix moved");
            ++stock;
            continue;
        }
        ++translated;
        ++sheets[row.texture-803];
        const auto &image=*name.draw.paint;
        check(!name.draw.canvas && image.bounds && image.texture.image.object==(enemy::image_owner|index),
              "ordered caption texture ownership");
        const auto &bounds=*image.bounds;
        const auto width=(bounds[2]-bounds[0])/16;
        check(width>=row.width && width<=enemy::width_limit && bounds[3]-bounds[1]==row.height*16 &&
              bounds[0]==(1728+221)*16 && bounds[1]==(1824+128)*16 &&
              image.uv==std::array<unsigned,4>{0,0,width*4*16,row.height*4*16},"enemy caption extent");
        check(images[index].uploads==1 && images[index].ink,"enemy caption ink");
        check(suffix.draw.vertices[0].x==old+(width-row.width)*16,"suffix is not after the native label");
        expanded+=width>row.width;
        aliases+=row.text==U"Странств. мечник" || row.text==U"Мать-бит (мод.)";
    }
    if(localized) {
        check(translated==135 && stock==11 && expanded>20 && aliases==2,"enemy coverage");
        for(auto count:sheets)check(count>=20,"enemy atlas coverage");
        select(0,0);
        auto wrong=completed(enemy::name_widget,0x14);
        st64(sp+2368,0x304968);
        check(!paint(wrong),"foreign enemy list caller");
        wrong=completed(enemy::name_widget,0x14);
        st64(sp+40,0x1510000); std::memcpy(g_ram+0x1510000,g_ram+enemy::name_widget,48);
        check(!paint(wrong),"copied enemy widget");
        wrong=completed(enemy::name_widget,0x14);
        ++wrong.draw.vertices[1].u;
        check(!paint(wrong),"foreign enemy UV");
        wrong=completed(enemy::name_widget,0x14);
        wrong.draw.texture.image.object+=320;
        check(!paint(wrong),"foreign enemy image");
        auto faint=completed(enemy::name_widget,0x14,64);
        check(paint(faint) && faint.draw.paint && !faint.draw.canvas &&
              faint.draw.vertices[0].rgba>>24==64 && images[0].uploads==1,"native material applies enemy fade");
        auto hidden=completed(enemy::name_widget,0x14,0);
        check(paint(hidden) && hidden.draw.material_only && !hidden.draw.paint,"invisible enemy caption drew pixels");
        wide_fringe(-138,0);
        wide_fringe(625,3);
    } else check(stock==enemy::captions.size() && translated==0,"Japanese enemy names changed");
    std::cout << "ENEMY SOURCE PASS translated=" << translated << " stock=" << stock << " expanded=" << expanded << '\n';
}
}

int main(int argc,char **argv) {
    try {
        check(argc==3,"ELF and localized flag required");
        std::ifstream input(argv[1],std::ios::binary);
        const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
        check(elf.size()==9974324,"exact retail ELF required");
        std::memcpy(ps2::g_ram+0x100000,elf.data()+4096,elf.size()-4096);
        run(std::string_view(argv[2])=="localized");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
