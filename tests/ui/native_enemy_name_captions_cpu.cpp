#include "at1_enemy_name_captions.hpp"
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
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("unexpected watch"); }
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

void select(unsigned index,unsigned letter) {
    Cpu cpu{};
    cpu.r[2].d[0]=record;
    cpu.r[16].d[0]=position;
    cpu.r[19].d[0]=enemy::list;
    cpu.r[21].d[0]=context;
    st16(record+40,std::uint16_t(index));
    st16(record+32768+3112,std::uint16_t(letter));
    st16(position,200);
    st16(position+2,130);
    incoming_enemy_name(cpu);
    check(cpu.r[4].w[0]==context && cpu.r[5].w[0]==enemy::list && cpu.r[6].w[0]==200 &&
          cpu.r[7].w[0]==130 && cpu.r[31].w[0]==original_name_return,"retail list arguments");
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
    c.r[22].d[0]=(1728+200)*16; c.r[30].d[0]=(1824+130)*16;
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

void run(bool localized) {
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
        if (paint(name) != expects || bool(name.draw.canvas) != expects)
            throw std::runtime_error("enemy caption admission for source row " + std::to_string(index));
        auto suffix=completed(enemy::letter_widget,psms[index%3]);
        if (index&1) st64(sp+2368,0x32b504);
        const auto old=suffix.draw.vertices[0].x;
        check(paint(suffix)==expects && !suffix.draw.canvas,"enemy suffix admission");
        if (!expects) {
            check(suffix.draw.vertices[0].x==old,"stock suffix moved");
            ++stock;
            continue;
        }
        ++translated;
        ++sheets[row.texture-803];
        const auto &canvas=*name.draw.canvas;
        check(canvas.width>=row.width && canvas.width<=enemy::width_limit && canvas.height==row.height &&
              canvas.x==221 && canvas.y==128 && canvas.raster_scale==4 && canvas.source_paint &&
              canvas.source_paint->x1==(canvas.x+int(canvas.width))*16,"enemy caption extent");
        check(std::find(canvas.rgba.begin(),canvas.rgba.end(),0x80fef1f1u)!=canvas.rgba.end(),"enemy caption ink");
        check(suffix.draw.vertices[0].x==old+(canvas.width-row.width)*16,"suffix is not after the native label");
        expanded+=canvas.width>row.width;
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
        check(paint(faint) && faint.draw.canvas,"enemy fade");
        check(std::any_of(faint.draw.canvas->rgba.begin(),faint.draw.canvas->rgba.end(),[](auto p){return p>>24==64;}),"enemy alpha");
        auto hidden=completed(enemy::name_widget,0x14,0);
        check(paint(hidden) && hidden.draw.material_only && !hidden.draw.canvas,"invisible enemy caption drew pixels");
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
