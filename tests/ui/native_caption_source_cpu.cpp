// Authenticated original retail writer is the geometry/accounting oracle.
// The default catalog has a controlled embedded font. Optional menu/System
// modes require the real installed catalog; neither claims game/GPU acceptance.
#include "../fixtures/ram_probe.hpp"
#include "../retail_ee_ram.hpp"
#include "at1_widescreen.hpp"
#include "at1_system_menu.hpp"
#include "at1_text_overlay.hpp"
#include "at1_primitive_source.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_battle_materials.hpp"
#include "at1_caption_image.hpp"
#include "at1_font_source.hpp"
#include "at1_map_captions.hpp"
#include "at1_result_captions.hpp"
#include "at1_tim2_transfer.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <bit>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <source_location>
#include <stdexcept>
#include <vector>
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {

std::uint64_t frame_count(){return 42;}
bool preempt(Cpu&){throw std::runtime_error("unexpected caption timeslice");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected caption division breakpoint");}

}
#include "caption_source_aot.inc"
namespace {
using namespace ps2;
unsigned checks{},cases{};
void check(bool value,std::source_location at=std::source_location::current()) {
    ++checks;if(!value)throw std::runtime_error("caption source case "+std::to_string(cases)+" line "+std::to_string(at.line()));
}
std::uint64_t frame(){return 42;}
std::vector<screen_source::Draw> draws;
bool capture(Cpu &,const screen_source::Draw &draw){draws.push_back(draw);return true;}
unsigned result_uploads{}, charge_uploads{}, charge_atlas_uploads{}, title_uploads{}, save_empty_uploads{}, map_uploads{}, panel_uploads{};
unsigned category_uploads{};
bool system_root_only{};
unsigned system_uploads{};
bool capture_caption_image(Cpu &,unsigned context,const at1_tim2_transfer::Upload &image) {
    namespace result=at1::result_captions;
    check(context==0 && image.valid() && image.source.native() && image.format==0);
    if ((image.source.object>>48)==0xca14) {
        // Measure the paint actually uploaded for every source caption, not
        // only its destination quad. Padding outside the authored slot stays
        // transparent, and the complete outline remains centered in that slot.
        unsigned slot_width=0,slot_height=0;
        bool town=false;
        const auto sprite=std::uint32_t(image.source.object);
        for(const auto &widget:at1::map_captions::widgets) {
            const auto count=widget.style==at1::map_captions::Style::town ?
                at1::map_captions::town_names.size() : at1::map_captions::world_names.size();
            for(unsigned index=0;index<count;++index) {
                const auto row=at1::map_captions::caption(widget,index);
                if(row.sprite==sprite) {
                    town=widget.style==at1::map_captions::Style::town;
                    slot_width=row.width*4;
                    slot_height=row.height*4;
                }
            }
        }
        check(slot_width && slot_height);
        check(image.width==std::bit_ceil(slot_width+1) && image.height==std::bit_ceil(slot_height+1));
        unsigned left=image.width,right=0,top=image.height,bottom=0;
        for(std::size_t i=3;i<image.pixels.size();i+=4) {
            check(image.pixels[i]<=128);
            if(!image.pixels[i])continue;
            const auto x=unsigned((i/4)%image.width),y=unsigned((i/4)/image.width);
            check(x<slot_width && y<slot_height);
            left=std::min(left,x);right=std::max(right,x+1);
            top=std::min(top,y);bottom=std::max(bottom,y+1);
        }
        check(left<right && top<bottom);
        check(std::abs(int(left+right)-int(slot_width))<=(town ? 2 : 8));
        check(std::abs(int(top+bottom)-int(slot_height))<=(town ? 2 : 8));
        ++map_uploads;return true;
    }
    if ((image.source.object>>48)==0xca13) {
        if(system_root_only) {
            const auto source=std::find_if(at1_texture_label_binding.sources.begin(),at1_texture_label_binding.sources.end(),
                [&](const auto &entry){return entry.sprite==std::uint32_t(image.source.object) &&
                    entry.paint==at1_texture_labels::CaptionStyle::system_option;});
            check(source!=at1_texture_label_binding.sources.end());
            unsigned ink=0;
            for(std::size_t i=3;i<image.pixels.size();i+=4) {
                check(image.pixels[i]<=128);ink+=image.pixels[i]!=0;
            }
            check(ink>0);++system_uploads;return true;
        }
        if (image.source.object==0xca13000000411ce0ull || image.source.object==0xca13000000411c90ull ||
            image.source.object==0xca13000000411ca4ull) {
            check(image.width==1024 && image.height==256);
            check(std::any_of(image.pixels.begin(),image.pixels.end(),[](auto value){return value!=0;}));
            ++title_uploads;
            return true;
        }
        const auto sprite=std::uint32_t(image.source.object);
        if (sprite==0x412db4) {
            check(image.width==256 && image.height==128);
            unsigned ink=0;
            for(std::size_t i=3;i<image.pixels.size();i+=4) {
                check(image.pixels[i]<=128);
                if(image.pixels[i])++ink;
            }
            check(ink>0);
            ++category_uploads;return true;
        }
        if (sprite==0x411a98 || sprite==0x411aac || sprite==0x4119e4) {
            check(image.width==(sprite==0x411aac ? 512u : 256u));
            check(image.height==(sprite==0x4119e4 ? 64u : 128u));
            unsigned ink=0;
            bool outline=false, body=false;
            for (std::size_t i=0;i<image.pixels.size();i+=4) {
                const auto color=ps2::load<std::uint32_t>(image.pixels.data()+i);
                check((color>>24)<=128);
                if (color>>24) ++ink;
                outline|=color==(sprite==0x4119e4 ? 0x80323232u : 0x80f2dbd4u);
                body|=sprite==0x4119e4 ? color==0x80ffffffu :
                    (color>>24)==128 && (color&0xff)<106 && ((color>>16)&0xff)>90;
            }
            check(ink>0 && outline && body);
            ++panel_uploads;
            return true;
        }
        check(image.width==1024 && image.height==128);
        unsigned ink=0;
        for(std::size_t i=0;i<image.pixels.size();i+=4) {
            const auto *color=image.pixels.data()+i;
            if(!color[3])continue;
            check(color[3]<=128 && color[0]==240 && color[1]==240 && color[2]==240);
            ++ink;
        }
        check(ink>0);
        ++save_empty_uploads;return true;
    }
    if ((image.source.object>>48)==0xca12) {
        const auto row=image.source.object&0xffff;
        if(row==4) {
            check(image.width==512 && image.height==512);
            const auto ink=[&](unsigned x,unsigned y,unsigned w) {
                unsigned solid=0, antialiased=0;
                for(unsigned j=0;j<36*4;++j)for(unsigned i=0;i<w*4;++i) {
                    const auto *color=image.pixels.data()+4*((y+j)*image.width+x+i);
                    check(color[3]<=128);
                    solid+=color[3]==128;
                    antialiased+=color[3]>0 && color[3]<128;
                }
                check(solid>1000 && antialiased>100);
            };
            for(unsigned i=0;i<10;++i)ink((1+i%4*31)*4,(1+i/4*38)*4,30);
            ink(64*4,77*4,41);
            ++charge_atlas_uploads;
            return true;
        }
        check(row>=1 && row<=3);
        const std::array<std::array<unsigned,3>,3> edges{{{220,0,133},{106,0,148},{123,10,5}}};
        unsigned matched=0;
        for (std::size_t i=0;i<image.pixels.size();i+=4) {
            const auto *color=image.pixels.data()+i;
            check(color[3]<=128);
            if (color[3] && color[0]==edges[row-1][0] && color[1]==edges[row-1][1] && color[2]==edges[row-1][2]) ++matched;
        }
        check(matched>0);++charge_uploads;return true;
    }
    const bool result_heading=image.source.object==result::native_image+result::name_slots.size()+2;
    const bool green=image.source.object==result::native_image+result::name_slots.size()+1;
    unsigned ink=0;
    for(unsigned i=0;i<image.pixels.size();i+=4) {
        const auto *color=image.pixels.data()+i;
        if(!color[3])continue;
        check(color[3]<=128 && (result_heading ||
            (color[0]==(green?52:255) && color[1]==(green?229:255) && color[2]==(green?180:255))));
        ++ink;
    }
    check(ink>0);
    ++result_uploads;
    return true;
}
constexpr unsigned outer=0x1800000,context=0x1700000;
Cpu prepare(unsigned widget,unsigned index,unsigned alpha,unsigned bad=0) {
    const bool command=widget==0x4a39a8,heading=widget==0x4a3a38;
    st64(outer+2216,0x1163f4);st64(outer+2256,0x11907c);
    st64(outer+2272,heading?0x1e6eb0:command?0x2ba510:0x2b8d70);
    st64(outer+(command?2312:2296),command?0x1cf1d0:0x2b9264);
    st64(outer+2368,0x1cf4a0);st32(0x4a2d78+16,124);st32(0x4a2d78+20,52);
    st32(0x4a2f28+16,124);st32(0x4a2f28+20,76);
    st16(widget+8,index);
    const auto sprite=ld32(widget)+20*index,slot=0xadeae0+unsigned(ld16(sprite))*320;
    st32(slot,64);st16(slot+16,0);st16(slot+26,64);st64(slot+32,0x2000050000000000ull);
    st32(context,kScratchpadBase);st32(context+4,kScratchpadBase);st32(context+48,0);st32(context+64,0);st32(context+100,0);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st64(0xa7a778,0x3f80000000808080ull|(std::uint64_t(alpha)<<24));st32(0xa7a798,0x1234);
    st64(outer-16,0x118b90);st32(at1_texture_label_binding.global_pointer-17172,100);
    if(bad==1)st64(outer-16,0x118b94);
    if(bad==2)st64(outer+2272,ld64(outer+2272)+4);
    Cpu c{};c.budget=100000;c.r[28].d[0]=at1_texture_label_binding.global_pointer;
    c.r[29].d[0]=outer-32;c.r[31].d[0]=0x114a70;c.r[21].d[0]=widget;c.r[23].d[0]=context;
    c.r[22].d[0]=(1728+100)*16;c.r[30].d[0]=(1824+100)*16;
    c.r[4].d[0]=context;c.r[5].d[0]=sprite;
    c.r[6].d[0]=c.r[22].d[0]+std::int16_t(ld16(widget+4))*16;
    c.r[7].d[0]=c.r[30].d[0]+std::int16_t(ld16(widget+6))*16;
    if(bad==3)++c.r[6].d[0];
    std::memset(g_spr,0xa5,kScratchpadSize);draws.clear();return c;
}

Cpu prepare_map(const at1::map_captions::Widget &widget,unsigned index) {
    auto c=prepare(widget.address,index,95);
    constexpr unsigned owner=0x1600100;
    st32(owner,widget.list);st16(owner+8,100);st16(owner+10,100);
    st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
    st64(outer+2304,0x11e430);st64(outer+2320,unsigned(widget.loop_index));
    st64(outer+2336,widget.caller);
    const auto row=at1::map_captions::caption(widget,index);
    const auto descriptor=0xadeae0+row.texture*320;
    st64(descriptor+32,0x2000050000000000ull|(std::uint64_t(row.exponent)<<26)|(std::uint64_t(row.exponent)<<30));
    return c;
}

void check_map_sources(std::vector<std::uint8_t> &before,bool localized,bool towns_only) {
    for(const auto &widget:at1::map_captions::widgets) {
        const bool town=widget.style==at1::map_captions::Style::town;
        if(towns_only && !town)continue;
        const auto count=town ?
            at1::map_captions::town_names.size() : at1::map_captions::world_names.size();
        for(unsigned index=0;index<count;++index) {
            ++cases;
            auto c=prepare_map(widget,index);
            std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
            caption_aot::native(c);
            check(draws.size()==1 && bool(draws[0].paint)==localized && !draws[0].canvas && !draws[0].caption);
            const auto &draw=draws[0];
            const auto row=at1::map_captions::caption(widget,index);
            if(localized) {
                // In TOWNMAP2 the title overlaps the medallion. Both languages
                // keep the retail quad and half-texel origin, even in widescreen.
                check(!draw.paint->bounds);
                check(draw.paint->uv==std::array<unsigned,4>{32,32,row.width*64+32,row.height*64+32});
            }
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==95);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(c.budget==original.budget && c.pc==original.pc);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        }
    }
    const auto worlds=towns_only ? 0u : 2*at1::map_captions::world_names.size();
    check(map_uploads==(localized ? worlds+at1::map_captions::town_names.size() : 0u));
}

void system_root_captions() {
    const auto &page=at1_system_page_binding;
    unsigned labels=0;
    for(const auto &source:at1_texture_label_binding.sources) {
        if(source.paint!=at1_texture_labels::CaptionStyle::system_option)continue;
        unsigned widget=0;
        for(unsigned offset=0;offset<page.widget_bytes;offset+=48) {
            const auto address=page.widgets+offset;
            if(ld32(address)==source.sprite && ld32(address+12)==0) {
                check(!widget);widget=address;
            }
        }
        check(widget!=0);++labels;
        for(unsigned opacity:{128u,64u,0u}) {
            ++cases;
            const auto initial=prepare(widget,0,opacity);
            auto original=initial;caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            auto native=prepare(widget,0,opacity);caption_aot::native(native);
            check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
            const auto &expected=draws[0];
            check(at1_ui_screen::xyz(expected.vertices[0])==words[6] && at1_ui_screen::xyz(expected.vertices[1])==words[8]);
            check(at1_ui_screen::uv(expected.vertices[0])==words[5] && at1_ui_screen::uv(expected.vertices[1])==words[7]);
            check(expected.vertices[0].rgba==std::uint32_t(words[4]) && native.pc==original.pc && native.budget==original.budget);

            auto direct=expected;direct.paint.reset();
            std::array<std::byte,sizeof(screen_source::Primitive)> primitive;
            std::memcpy(primitive.data(),static_cast<screen_source::Primitive *>(&direct),primitive.size());
            Cpu detached{};detached.budget=1000;
            check(at1_texture_labels::draw_system_source(detached,source.sprite,direct));
            check(direct.paint && direct.paint->texture==expected.paint->texture && direct.paint->uv==expected.paint->uv &&
                  direct.paint->bounds==expected.paint->bounds && !direct.paint->projective_uv && !expected.paint->projective_uv);
            check(std::memcmp(primitive.data(),static_cast<screen_source::Primitive *>(&direct),primitive.size())==0);
            check(detached.budget==1000 && detached.pc==0);
            for(unsigned fault=0;fault<4;++fault) {
                auto refused=expected;refused.paint.reset();
                auto sprite=source.sprite;
                if(fault==0)sprite+=1;
                if(fault==1)refused.texture.image.object+=320;
                if(fault==2)refused.vertices[1].u+=16;
                if(fault==3)refused.vertices[0].rgba=(refused.vertices[0].rgba&0xffffffu)|(129u<<24);
                check(!at1_texture_labels::draw_system_source(detached,sprite,refused) && !refused.paint);
            }
        }
    }
    check(labels==6 && system_uploads==labels);
    std::printf("NATIVE_SYSTEM_CAPTION_SOURCE PASS labels=%u cases=%u checks=%u catalog=installed geometry=original_aot image=retained_exact\n",labels,cases,checks);
}

// Preserve every channel, even nonzero RGB beneath alpha=0, and the zero
// sampling border. The same bytes must survive loss of a GPU publication.
std::vector<std::uint8_t> expected_retained;
unsigned retained_uploads{};
bool retained_failure{};
bool capture_retained(Cpu &,unsigned context,const at1_tim2_transfer::Upload &value) {
    check(context==0 && value.valid() && value.width==32 && value.height==16 && value.format==0);
    check(std::equal(value.pixels.begin(),value.pixels.end(),expected_retained.begin(),expected_retained.end()));
    ++retained_uploads;return !retained_failure;
}
void retained_caption() {
    namespace image=at1_caption_image;
    at1::native_ui::Canvas canvas{0,0,9,5,{},2};
    canvas.rgba.resize(18*10);
    canvas.rgba[0]=0x12345678;
    canvas.rgba[4]=0x001f80ff;  // RGB retained even without alpha.
    canvas.rgba[5*18+17]=0x80ffc0aa;
    canvas.rgba.back()=0x70fa2456;
    const auto packed=image::prepare(canvas);
    expected_retained.assign(32*16*4,0);
    for(unsigned y=0;y<10;++y)for(unsigned x=0;x<18;++x)
        for(unsigned c=0;c<4;++c)expected_retained[(y*32+x)*4+c]=std::uint8_t(canvas.rgba[y*18+x]>>(c*8));
    const auto sink=at1_tim2_transfer::submit.exchange(capture_retained);
    Cpu cpu{};screen_source::Draw draw;
    constexpr scene_source::ImageSource id{at1_tim2_transfer::kNativeSourceBit|0x47,0,0};
    check(image::paint(cpu,packed,id,{0,0,18*16,10*16},draw));
    check(retained_uploads==1);
    const auto first=draw.paint->texture;
    check(image::paint(cpu,packed,id,{0,0,18*16,10*16},draw));
    check(retained_uploads==1 && draw.paint->texture==first);
    at1_tim2_transfer::reset_publications();
    check(image::paint(cpu,packed,id,{0,0,18*16,10*16},draw));
    check(retained_uploads==2 && draw.paint->texture==first);

    // Empty ink is still a valid, all-zero original-sized texture. A failed
    // publication must not install a paint or mark the source as resident.
    std::fill(canvas.rgba.begin(),canvas.rgba.end(),0);
    const auto empty=image::prepare(canvas);
    std::fill(expected_retained.begin(),expected_retained.end(),0);
    constexpr scene_source::ImageSource empty_id{at1_tim2_transfer::kNativeSourceBit|0x48,0,0};
    draw.paint.reset();
    retained_failure=true;
    bool threw=false;
    try {image::paint(cpu,empty,empty_id,{0,0,18*16,10*16},draw);}
    catch(const std::runtime_error &) {threw=true;}
    check(threw && !draw.paint && !at1_tim2_transfer::published(empty_id) && retained_uploads==3);
    retained_failure=false;
    check(image::paint(cpu,empty,empty_id,{0,0,18*16,10*16},draw));
    check(retained_uploads==4 && at1_tim2_transfer::published(empty_id));
    at1_tim2_transfer::submit.store(sink);
    at1_tim2_transfer::reset_publications();
}

enum class ResultPath { names, settled, animated, stretched };
Cpu prepare_result(ResultPath path,unsigned index,bool foreign=false) {
    namespace result=at1::result_captions;
    const bool names=path==ResultPath::names,stretched=path==ResultPath::stretched;
    const auto &w=names?result::names:result::recovery;
    auto c=prepare(w.widget,index,95);
    const auto texture=0xadeae0+w.texture*320;
    st64(texture+32,0x2000050000000000ull|(std::uint64_t(w.tw)<<26)|(std::uint64_t(w.th)<<30));
    constexpr unsigned owner=0x1600100, item=13;
    st32(w.widget+12,0);
    const unsigned x=1728+100,y=1824+100;
    if(names) {
        st16(owner+0x3ee0,2);st16(owner+0x108,std::uint16_t(index));
        st32(owner+0xd4,x*16);st32(owner+0xd8,y*16);
        st64(outer+2256,foreign?0x322ef4:0x322ef8);st64(outer+2240,owner);st64(outer+2248,1);
    } else if(path==ResultPath::settled) {
        st16(owner+4,25);st16(owner+6,10);st64(owner+0x38+item*0x6e0,1ull<<33);
        st64(outer+2240,owner);st64(outer+2248,item);st64(outer+2256,0x11907c);
        st64(outer+2272,0x324950);
        c.r[6].d[0]=(1728+25+228+278)*16;c.r[7].d[0]=(1824+10+38+26)*16;
    } else {
        const unsigned effect=owner+0x30+item*0x6e0;
        st32(w.widget+12,39);
        st32(effect,w.widget);st64(effect+8,0);st8(effect+4,3);st8(effect+13,foreign?0x38:0x39);
        st64(outer+2216,0x180aac);st64(outer+2264,effect);st64(outer+2312,stretched?0x180050:0x180434);
        st64(outer+2400,owner);st64(outer+2408,item);st64(outer+2456,0x3249b4);
        if(stretched) {
            st64(outer-16,0x118c4c);c.r[31].d[0]=0x115980;
            c.r[8].d[0]=122*16;c.r[9].d[0]=45*16;
        }
    }
    return c;
}

Cpu prepare_charge(unsigned widget,unsigned caller,unsigned scale) {
    auto c=prepare(widget,0,95);
    constexpr unsigned texture=0xadeae0+815*320;
    st64(texture+32,0x2000050000000000ull|(8ull<<26)|(8ull<<30));
    st64(outer-16,0x118880);st64(outer+2272,caller);c.r[31].d[0]=0x115928;
    const auto sprite=ld32(widget);
    c.r[8].d[0]=ld16(sprite+10)*scale;c.r[9].d[0]=ld16(sprite+12)*scale;
    return c;
}
}
int main(int argc,char **argv)try {
    const std::string_view mode=argc==4 ? std::string_view(argv[3]) : std::string_view{};
    system_root_only=mode=="system-root";
    const bool heading_case=mode=="heading-jp-4x3" || mode=="heading-jp-16x9" ||
        mode=="heading-ru-4x3" || mode=="heading-ru-16x9";
    const bool heading_ru=mode.starts_with("heading-ru-");
    check(argc==3 || mode=="menu-panels" || system_root_only || heading_case);
    const auto elf=fixture::load_retail_ram(argv[1]);
    source_memory_revision::replace_ram(g_ram);std::string error;
    if ((!heading_case || heading_ru) && !at1_texture_labels::load_catalog(argv[2],at1_texture_label_binding,error))
        throw std::runtime_error(error);
    at1_texture_labels::startup_binding=&at1_texture_label_binding;
    at1::hud_source::frame_provider=frame;screen_source::submit=capture;at1_tim2_transfer::submit=capture_caption_image;
    retained_caption();
    if(system_root_only) {system_root_captions();return 0;}
    if(heading_case) {
        // Use the real wide source observer, not a second fabricated
        // geometry contract. The JP mode starts without a caption catalog.
        const bool wide=mode.ends_with("16x9");
        auto &patch=at1_widescreen::session();
        if(wide && !patch.bind_cold_boot(std::span<const std::uint8_t>(elf),error))
            throw std::runtime_error(error);
        at1::camera::request_aspect(wide ? at1::camera::wide_aspect : at1::camera::classic_aspect);
        at1::camera::latch_aspect();
        at1::window_ui::publish_display({wide?640:480,360,wide?640:480,360,1});
        if(wide)check(patch.begin_frame(42));
        namespace bm=at1::battle_materials;
        const auto catalog=std::make_shared<at1::resources::SourceCatalog>();
        const auto &sheet=bm::sheets[unsigned(bm::Atlas::headings)];
        catalog->assets.push_back({"source:retail-heading-fixture",std::string(bm::container),
            std::string(sheet.path)+".lzr",0,0,0,{}});
        bm::sources.publish(catalog);
        std::shared_ptr<const at1::image::Data> ink;
        std::vector<std::uint8_t> before(kRamSize);
        for(bool delivered:{false,true}) {
            bm::battle_resource_served=delivered;
            const auto initial=prepare(0x4a3a38,0,95);
            st64(0xadeae0+786*320+32,0x2000050000000000ull|(std::uint64_t(sheet.psm)<<20)|
                (std::uint64_t(sheet.width_bits)<<26)|(std::uint64_t(sheet.height_bits)<<30));
            std::memcpy(before.data(),g_ram,kRamSize);auto original=initial;
            caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(g_ram,before.data(),kRamSize);
            std::memset(g_spr,0xa5,kScratchpadSize);auto native=initial;caption_aot::native(native);
            check(draws.size()==1);const auto &draw=draws.front();
            check(draw.count==2 && draw.texture.image.object==0xadeae0+786*320);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[1].rgba==draw.vertices[0].rgba);
            check(native.pc==original.pc && native.budget==original.budget);
            if(!heading_ru)check(!draw.canvas && !draw.caption && !draw.paint);
            else if(delivered) {
                check(draw.caption && !draw.canvas && draw.caption->image==ink);
                check(draw.caption->rect==std::array<unsigned,4>{38,63,83,40});
            } else {
                check(draw.canvas && !draw.caption && draw.canvas->width==83 && draw.canvas->height==40);
                check(at1::native_ui::valid(*draw.canvas) && draw.canvas->source_paint.has_value());
                ink=draw.canvas->caption;check(bool(ink));
            }
        }
        check_map_sources(before,heading_ru,true);
        if(wide)check(patch.finish_frame(42).aspect==at1_widescreen::DisplayAspect::hor_plus_16_9);
        std::printf("PASS %s: original source geometry and both caption policies\n",argv[3]);
        return 0;
    }
    std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
    std::vector<at1::native_ui::Canvas> canvases;
    for(const unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u,0x4a3a38u,0x4a2dd8u,0x4a2f88u,0x4a30a8u}) {
        const unsigned count=widget==0x4a39a8?10:widget==0x4a2da8||widget==0x4a2f58?8:1;
        for(unsigned index=0;index<count;++index)for(unsigned opacity:{128u,64u}) {
            ++cases;const auto initial=prepare(widget,index,opacity);
            std::memcpy(before.data(),g_ram,kRamSize);auto original=initial;caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
            std::memset(g_spr,0xa5,kScratchpadSize);auto translated=initial;
            // Keep an unrelated deferred RGB write in flight through the
            // actual caption author's descriptor, code and caller checks.
            constexpr unsigned capture=0x1d00000;
            const bool probe=index==0 && opacity==128;
            bool joined=false;
            if(probe)publish_ram_probe(capture,1,[&](std::uint8_t *dst){*dst=71;joined=true;});
            caption_aot::native(translated);
            if(probe)check(!joined);
            check(draws.size()==1 && draws[0].canvas.has_value());const auto &draw=draws[0];const auto &canvas=*draw.canvas;
            check(at1::native_ui::valid(canvas) && canvas.source_paint.has_value());
            check(draw.count==2 && draw.texture.image.object==0xadeae0+unsigned(ld16(initial.r[5].w[0]))*320);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[1].rgba==draw.vertices[0].rgba);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            const auto &paint=*canvas.source_paint;
            check(paint.x0==int(words[6]&65535)-1728*16 && paint.y0==int((words[6]>>16)&65535)-1824*16);
            check(paint.x1==int(words[8]&65535)-1728*16 && paint.y1==int((words[8]>>16)&65535)-1824*16);
            check(paint.depth==0x1234 && paint.opacity==opacity);
            check(canvas.x==paint.x0/16 && canvas.y==paint.y0/16);
            check(std::memcmp(expected.data(),g_ram,context)==0 &&
                  std::memcmp(expected.data()+context+104,g_ram+context+104,kRamSize-context-104)==0);
            if(probe)check(ld8(capture)==71 && joined);
            check(translated.r[29].d[0]==original.r[29].d[0] && translated.pc==original.pc && translated.budget==original.budget);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
            check(canvas.rgba.empty() && canvas.caption && canvas.tint==std::uint32_t(words[4]));
            check(std::any_of(canvas.pixels().begin(),canvas.pixels().end(),[](auto p){return p>>24;}));
            if(opacity==128)canvases.push_back(canvas);
            else {
                const auto &opaque=canvases.back();
                check(canvas.caption==opaque.caption);
                for(const auto pixel:canvas.pixels()) {
                    const auto full=at1::native_ui::tint_pixel(pixel,opaque.tint);
                    const auto half=at1::native_ui::tint_pixel(pixel,canvas.tint);
                    check((half&0xffffff)==(full&0xffffff) && (half>>24)==(full>>24)/2);
                }
            }
        }
    }
    // Exercise the new source-owned material policy through the same actual
    // retail writer. The catalog supplies selected identity; the independent
    // HUD fixture separately authenticates complete indexed bytes and CLUTs.
    namespace battle=at1::battle_materials;
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    for(const auto &sheet:battle::sheets)
        catalog->assets.push_back({"source:retail-widget-fixture",std::string(battle::container),
            std::string(sheet.path)+".lzr",0,0,0,{}});
    battle::sources.publish(catalog);battle::battle_resource_served=true;
    std::vector<screen_source::CaptionPaint> selected;
    unsigned prepared_row=0;
    for(const unsigned widget:{0x4a39a8u,0x4a2da8u,0x4a2f58u,0x4a3a38u,0x4a2dd8u,0x4a2f88u,0x4a30a8u}) {
        const unsigned count=widget==0x4a39a8?10:widget==0x4a2da8||widget==0x4a2f58?8:1;
        for(unsigned index=0;index<count;++index,++prepared_row)for(unsigned opacity:{128u,64u}) {
            ++cases;const auto initial=prepare(widget,index,opacity);
            const auto texture=ld16(initial.r[5].w[0]);
            const auto atlas=texture==790 ? battle::Atlas::commands : texture==786 ? battle::Atlas::headings : battle::Atlas::names;
            const auto &sheet=battle::sheets[unsigned(atlas)];
            st64(0xadeae0+unsigned(texture)*320+32,0x2000050000000000ull|(std::uint64_t(sheet.psm)<<20)|
                (std::uint64_t(sheet.width_bits)<<26)|(std::uint64_t(sheet.height_bits)<<30));
            std::memcpy(before.data(),g_ram,kRamSize);auto original=initial;caption_aot::retail(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
            std::memset(g_spr,0xa5,kScratchpadSize);auto translated=initial;
            caption_aot::native(translated);
            check(draws.size()==1 && draws[0].caption && !draws[0].canvas);
            const auto &draw=draws[0];const auto &paint=*draw.caption;
            check(draw.count==2 && draw.texture.image.object==0xadeae0+unsigned(texture)*320);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[1].rgba==draw.vertices[0].rgba);
            check(paint.image==canvases[prepared_row].caption && paint.original->original_name==std::string(sheet.path)+".lzr");
            check(std::memcmp(expected.data(),g_ram,context)==0 &&
                  std::memcmp(expected.data()+context+104,g_ram+context+104,kRamSize-context-104)==0);
            check(translated.r[29].d[0]==original.r[29].d[0] && translated.pc==original.pc && translated.budget==original.budget);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
            selected.push_back(paint);
        }
    }
    battle::sources.publish(nullptr);battle::battle_resource_served=false;catalog.reset();
    check(selected.front().image==canvases.front().caption && selected.front().original &&
          selected.front().original->original_name.ends_with("AT_RING_MOJI.tm2.lzr"));
    for(bool tight:{false,true}) {
        ++cases;constexpr unsigned widget=0x419760,owner=0x1600100;
        const unsigned opacity=tight?64:128;
        auto c=prepare(widget,10,opacity);c.budget=tight?64:100000;
        st32(owner-100,0x418170);st32(owner,widget);st32(owner+8,0);
        st32(owner+96,1);st32(owner+100,0x426c90);st32(owner+108,(20u<<16)|209u);
        st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
        st64(outer+2304,0x11e430);st64(outer+2320,owner);st64(outer+2336,0x2bfb88);
        c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
        c.r[6].d[0]=(1728+130-84/2)*16;c.r[7].d[0]=(1824+19)*16;
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        check(draw.paint->bounds==std::array<unsigned,4>{(1728+53)*16,(1824+19)*16,(1728+207)*16,(1824+51)*16});
        check(draw.paint->uv==std::array<unsigned,4>{0,0,154*64,32*64});
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==opacity);
        check(c.budget==original.budget && (c.budget<0)==tight);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
    }
    check(title_uploads==1);
    // Inventory initializes the real 421260 list at (59,50). The same
    // materials label is reused by Shop through the 4333e0 descriptor.
    for(unsigned widget:{0x421320u,0x4333e0u})for(unsigned opacity:{128u,64u}) {
        ++cases;
        constexpr unsigned sprite=0x412db4,slot=0xadeae0+30*320;
        check(ld32(widget)==sprite && ld16(widget+4)==3 && ld16(widget+6)==20);
        auto c=prepare(widget,0,opacity);
        c.r[22].d[0]=(1728+59)*16;c.r[30].d[0]=(1824+50)*16;
        c.r[6].d[0]=(1728+62)*16;c.r[7].d[0]=(1824+70)*16;
        st64(slot+32,0x2000050000000000ull|(std::uint64_t(7)<<26)|(std::uint64_t(7)<<30));
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);
        check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        check(draw.texture.image.object==slot && !draw.paint->bounds && draw.blend);
        check(draw.paint->texture.image.object==0xca13000000412db4ull);
        check(draw.paint->uv==std::array<unsigned,4>{32,32,38*64+32,21*64+32});
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(draw.topology==scene_source::WorldTopology::rectangle && draw.fixed_uv && draw.textured && draw.blend && draw.vertices[1].rgba==std::uint32_t(words[4]) &&
              draw.vertices[0].rgba>>24==opacity && draw.vertices[1].z==0x1234);
        check(c.budget==original.budget && c.pc==original.pc);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
    }
    check(category_uploads==1);
    // A tilted save slot enters the production fogged STQ writer. Its
    // localized image must keep the actual source geometry and texture latch.
    for (unsigned variant=0;variant<4;++variant) {
        ++cases;draws.clear();
        constexpr unsigned record=0x1701000,parameters=0x1702000,atlas=0xadeae0+18*320;
        const auto float_at=[](unsigned addr,float value){st32(addr,std::bit_cast<unsigned>(value));};
        Cpu c{};c.budget=1000;c.r[16].w[0]=record;c.r[20].w[0]=parameters;c.r[29].w[0]=outer;
        st64(outer+64,0x12de68);st64(outer+104,0x12ddec);st64(outer+128,variant==2 ? 0x30d0f0 : 0x30d0f4);
        st64(atlas+32,0x2000050000000000ull|(8ull<<26)|(7ull<<30));
        st32(record+208,18);st32(record+64,96);st32(record+68,80);st32(record+72,64);st32(record+76,48);
        float_at(parameters+32,32768.f);float_at(parameters+40,91.f);
        for(unsigned i=0;i<4;++i) {
            float_at(outer+i*4,float(i+1)*.125f);
            float_at(record+80+i*16,(73.5f+(i&1 ? 163.f : 0.f)+(variant==3 ? 1.f : 0.f))/256);
            float_at(record+84+i*16,(66.5f+(i&2 ? 16.f : 0.f))/128);
            float_at(record+88+i*16,1.f);
            st32(record+144+i*16,28000+100*(i&1));st32(record+148+i*16,29000+100*(i&2));
            st32(record+152+i*16,0x12340);st32(record+156+i*16,20+i);
        }
        if (variant==1) {
            // The first half is clipped, but the other triangle retains the
            // same immutable image and the UV transform over its vertices.
            float_at(parameters+32,21.f);float_at(parameters+36,23.f);
            float_at(parameters+44,91.f);float_at(parameters+40,2139.f);
            st32(parameters+56,0);st32(parameters+60,1);st32(parameters+72,2139);
        }
        at1_primitive_source::fog_strip(c);
        check(draws.size()==1 && draws[0].count==(variant==1 ? 3u : 4u) && draws[0].fog);
        const auto &draw=draws[0];
        check(draw.texture.image.object==atlas && draw.texture.tex0==ld64(atlas+32));
        check(draw.topology==scene_source::WorldTopology::strip && draw.textured && draw.fog && draw.smooth && draw.blend && !draw.fixed_uv && bool(draw.paint)==(variant<2));
        if (draw.paint) {
            check(draw.paint->projective_uv.has_value() && !draw.paint->bounds && !draw.canvas);
            check(draw.paint->texture.image.object==0xca130000004157d0ull);
            const auto &uv=*draw.paint->projective_uv;
            for(unsigned i=0;i<draw.count;++i) {
                const auto &p=draw.vertices[i];const auto corner=i+unsigned(variant==1);
                check(p.rgba==0x30405060 && p.z==0x1234 && p.fog==91);
                const auto x=(p.s*uv.scale_s+p.q*uv.offset_s)/p.q;
                const auto y=(p.t*uv.scale_t+p.q*uv.offset_t)/p.q;
                check(std::abs(x-(.5f+(corner&1 ? 163.f : 0.f))*4.f/1024.f)<1e-6f);
                check(std::abs(y-(.5f+(corner&2 ? 16.f : 0.f))*4.f/128.f)<1e-6f);
            }
        }
    }
    check(save_empty_uploads==1);
    if (argc==4) {
        // 30bfb0's Save/Load owner differs from the field menu. Only the
        // translated ink widens; compare the source command against retail.
        for(unsigned index:{6u,7u})for(unsigned parent:{0x30c31cu,0x30c3a0u})for(unsigned fault=0;fault<5;++fault) {
            ++cases;
            constexpr unsigned carousel=0x1600000,owner=carousel+100;
            auto c=prepare(0x419760,index,128);
            const auto width=ld16(c.r[5].w[0]+10);
            c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
            c.r[6].d[0]=(1728+130-width/2)*16;c.r[7].d[0]=(1824+19)*16;
            st32(carousel,0x418170);st32(owner,0x419760);st32(owner+8,0);st32(owner+96,1);
            st32(c.r[28].w[0]-20544,carousel+(fault==1 ? 16 : 0));
            st16(carousel+63078,fault==2 ? 0 : index==6 ? 3 : 2);
            st64(outer+2224,owner);st64(outer+2272,0x11e4e8);st64(outer+2288,owner);
            st64(outer+2304,0x11e430);st64(outer+2320,0xade9c0);
            st64(outer+2336,fault==3 ? 0x2bfb88 : 0x30bfe8);
            st64(outer+2360,fault==4 ? 0x30c334 : parent);
            auto retail=c;caption_aot::retail(retail);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            caption_aot::native(c);
            check(draws.size()==1 && !draws[0].canvas && bool(draws[0].paint)==!fault);
            const auto &draw=draws[0];
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            if(!fault)check(draw.paint->bounds==std::array<unsigned,4>{(1728+53)*16,(1824+19)*16,
                                                                   (1728+207)*16,(1824+51)*16});
        }
        check(title_uploads==3);
        struct Row {unsigned widget,sprite,texture,u,v,width,height,tex_w,tex_h;};
        constexpr Row panels[]{
            {0x417fc0,0x411a98,60,208,21,48,18,8,7},
            {0x417d80,0x411aac,60,185,0,71,21,8,7},
            {0x435ae0,0x411aac,60,185,0,71,21,8,7},
            {0x418440,0x4119e4,57,26,8,47,14,7,7},
            {0x42c990,0x4119e4,57,26,8,47,14,7,7},
        };
        for (const auto &row:panels) {
            check(ld32(row.widget)==row.sprite && ld32(row.widget+8)==0 && ld32(row.widget+12)==0);
            for (unsigned opacity:{128u,64u}) {
                ++cases;
                auto c=prepare(row.widget,0,opacity);
                const auto slot=0xadeae0+row.texture*320;
                const auto tex0=0x2000050000000000ull|(std::uint64_t(row.tex_w)<<26)|(std::uint64_t(row.tex_h)<<30);
                st64(slot+32,tex0);
                std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
                std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
                std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
                caption_aot::native(c);
                check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
                const auto &draw=draws[0];
                check(draw.count==2 && draw.texture.image.object==slot && !draw.paint->bounds);
                check(draw.paint->texture.image.object==(0xca13000000000000ull|row.sprite));
                check(draw.paint->uv==std::array<unsigned,4>{32,32,row.width*64+32,row.height*64+32});
                check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
                check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
                check(draw.vertices[0].u==row.u*16+8 && draw.vertices[0].v==row.v*16+8);
                check(draw.vertices[0].rgba==std::uint32_t(words[4]) && draw.vertices[0].rgba>>24==opacity);
                check(c.budget==original.budget && c.pc==original.pc);
                check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
            }
        }
        check(panel_uploads==3);
    }
    check_map_sources(before,true,false);
    for(const auto path:{ResultPath::names,ResultPath::settled,ResultPath::animated,ResultPath::stretched}) {
        const bool stretched=path==ResultPath::stretched,name=path==ResultPath::names;
        for(unsigned i=0;i<(name?8u:1u);++i) {
            ++cases;
            auto c=prepare_result(path,i);
            std::memcpy(before.data(),g_ram,kRamSize);auto original=c;
            (stretched?caption_aot::retail_stretched:caption_aot::retail)(original);
            std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
            (stretched?caption_aot::native_stretched:caption_aot::native)(c);
            check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
            const auto &draw=draws[0];
            check(draw.projection==screen_source::Projection::source_right_edge);
            check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
            check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
            check(draw.vertices[0].rgba==std::uint32_t(words[4]) && c.budget==original.budget && c.pc==original.pc);
            const auto slot=name?at1::result_captions::name_slots[i]:at1::result_captions::recovery_slot;
            const std::array<unsigned,4> expected_uv{32,32,slot.width*64+(stretched?0u:32u),
                                                         slot.height*64+(stretched?0u:32u)};
            check(draw.paint->uv==expected_uv);
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        }
    }
    check(result_uploads==9);
    auto foreign_name=prepare_result(ResultPath::names,0,true);caption_aot::native(foreign_name);
    check(draws.size()==1 && !draws[0].paint);
    auto foreign_animation=prepare_result(ResultPath::stretched,0,true);caption_aot::native_stretched(foreign_animation);
    check(draws.size()==1 && !draws[0].paint);
    const unsigned owner_call=ld32(0x322ef0);
    st32(0x322ef0,owner_call^1u);
    auto changed_call=prepare_result(ResultPath::names,0);caption_aot::native(changed_call);
    check(draws.size()==1 && !draws[0].paint);
    st32(0x322ef0,owner_call);
    auto restored_call=prepare_result(ResultPath::names,0);caption_aot::native(restored_call);
    check(draws.size()==1 && draws[0].paint && result_uploads==9);
    using at1::result_captions::Panel;
    for(const auto &row:at1::result_captions::captions) {
      const auto variants=row.panel==Panel::grades?4u:row.owner.widget==0x4a4368?2u:1u;
      for(unsigned variant=0;variant<variants;++variant) {
        ++cases;
        const auto widget=row.owner.widget+(row.panel==Panel::grades?variant*288:0);
        const bool wrapped=row.panel==Panel::magic || row.panel==Panel::items;
        unsigned call=0,position=0;
        switch(row.panel) {
        case Panel::title:call=0x322de8;position=4;break;
        case Panel::money:call=0x322e20;position=68;break;
        case Panel::party:call=0x322ef0;position=0xd4;break;
        case Panel::stats:call=0x323090;position=0x3c04;break;
        case Panel::grades:call=0x323e84;position=52+96*2;break;
        case Panel::items:call=0x323c98;break;
        case Panel::magic:call=0x3248bc;break;
        }
        const auto make=[&](unsigned caller,bool shifted=false) {
            if(widget==0x4a4368)st16(widget+4,variant?256:150);
            auto c=prepare(widget,row.index,95);
            constexpr unsigned result_owner=0x1600100;
            const auto texture=0xadeae0+row.owner.texture*320;
            st64(texture+32,0x2000050000000000ull|(std::uint64_t(row.owner.tw)<<26)|(std::uint64_t(row.owner.th)<<30));
            const bool item=row.panel==Panel::items || row.panel==Panel::grades;
            st64(outer+2240,item?0:result_owner);st64(outer+2248,item?result_owner:1);
            st64(outer+(wrapped?2272:2256),caller);
            if(wrapped) {
                st8(result_owner+40,95);st16(result_owner+4,100+unsigned(shifted));st16(result_owner+6,100);
                st16(result_owner+0x9e7e,row.index);st16(0x4a5238+8,row.index);
            } else {
                st32(result_owner+position,std::uint32_t(c.r[22].d[0])+unsigned(shifted));
                st32(result_owner+position+4,std::uint32_t(c.r[30].d[0]));
            }
            if(row.panel==Panel::party) {
                st16(result_owner+0x3ee0,2);st16(result_owner+0x108,7);st16(0x4a3d08+8,7);
            }
            if(row.panel==Panel::grades) {st16(result_owner+432,3);st64(outer+2192,2);}
            return c;
        };
        auto c=make(call+8);
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native(c);
        check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        // The caption image inherits its pane's aperture. The separate
        // title ribbon keeps its original animation on the full chart.
        check(draw.projection==(row.panel!=Panel::title ?
            screen_source::Projection::source_right_edge : screen_source::Projection::scene));
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && c.budget==original.budget && c.pc==original.pc);
        check((draw.paint->uv==std::array<unsigned,4>{32,32,row.slot.width*64+32,row.slot.height*64+32}));
        auto bad=make(call+4);caption_aot::native(bad);
        check(draws.size()==1 && !draws[0].paint);
        auto off=make(call+8,true);caption_aot::native(off);
        check(draws.size()==1 && !draws[0].paint);
        if(row.panel==Panel::grades || row.panel==Panel::magic) {
            auto stale=make(call+8);
            if(row.panel==Panel::grades)st64(outer+2192,3);
            else st16(0x1600100+0x9e7e,(row.index+1)%3);
            caption_aot::native(stale);check(draws.size()==1 && !draws[0].paint);
        }
        const auto opcode=ld32(call);
        st32(call,opcode^1u);
        auto modified=make(call+8);caption_aot::native(modified);
        check(draws.size()==1 && !draws[0].paint);
        st32(call,opcode);
      }
    }
    check(result_uploads==26); // Four grades and both total placements reuse the same images.
    // Item text and dividers enter the source FIFO without the sprite hook.
    for(const auto &[leaf,frame]:std::array{std::pair{0x1324e0u,4464u},std::pair{0x116940u,2336u}}) {
        constexpr unsigned sp=outer-8192;
        Cpu c{}; c.r[29].d[0]=sp; c.r[31].d[0]=leaf;
        st64(sp+64,leaf);
        st64(sp+frame-40,0x1163f4);
        for(unsigned owner:{0x323e8cu,0x322df0u}) {
            st64(sp+frame,owner);
            screen_source::Primitive draw;
            draw.count=2;draw.vertices[1].x=(1728+646)*16;
            at1_widescreen::Patch::result_leaf_aperture(c,draw);
            check(draw.projection==(owner==0x323e8c ?
                screen_source::Projection::source_right_edge : screen_source::Projection::scene));
        }
    }

    constexpr std::array charge_owners{
        std::pair{0x4a7f98u,0x307a28u},std::pair{0x4a7ff8u,0x307a40u},std::pair{0x4a80e8u,0x307b28u}
    };
    for (const auto &[widget,caller]:charge_owners) for (const unsigned scale:{16u,22u}) {
        auto c=prepare_charge(widget,caller,scale);
        std::memcpy(before.data(),g_ram,kRamSize);auto original=c;caption_aot::retail_stretched(original);
        std::array<std::uint64_t,10> words;std::memcpy(words.data(),g_spr,sizeof words);
        std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
        caption_aot::native_stretched(c);
        check(draws.size()==1 && draws[0].paint && !draws[0].canvas);
        const auto &draw=draws[0];
        check(at1_ui_screen::xyz(draw.vertices[0])==words[6] && at1_ui_screen::xyz(draw.vertices[1])==words[8]);
        check(at1_ui_screen::uv(draw.vertices[0])==words[5] && at1_ui_screen::uv(draw.vertices[1])==words[7]);
        check(draw.vertices[0].rgba==std::uint32_t(words[4]) && c.budget==original.budget && c.pc==original.pc);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}));
        ++cases;
    }
    check(charge_uploads==3);
    // The effect's sign reaches the type-7 writer; the live decimal run
    // reaches the right-aligned type-22 number writer at the same ordered slot.
    auto percent=prepare_charge(0x4a8058,0x307a58,16);
    caption_aot::native_stretched(percent);
    check(draws.size()==1 && draws[0].paint && charge_atlas_uploads==1);
    const auto charge_atlas=draws.front().paint->texture;
    check(draws.front().paint->uv[0]/64==64 && draws.front().paint->uv[1]/64==77);
    const auto run=[&](unsigned caller) {
        draws.clear();
        constexpr auto sp=outer-8192;
        constexpr std::array<unsigned,3> digits{1,9,0};
        Cpu c{};
        set32(c.r[29],sp);set32(c.r[21],digits.size());
        for(unsigned i=0;i<digits.size();++i) {
            st32(sp+16*i,0x4a1940+20*digits[i]);
            st16(sp+16*i+8,416+30*i);st16(sp+16*i+10,125);
            st8(sp+16*i+12,96);
        }
        st64(sp+4216,0x119a88);st64(sp+4224,0x11a8f4);st32(sp+4280,0x4a8088);
        st64(sp+4296,0x11ba08);st64(sp+4336,0x118248);st64(sp+6568,0x1163f4);
        st64(sp+6608,0x11907c);st64(sp+6624,caller);st64(sp+6648,0x2f41c4);
        st64(sp+6672,0x1cf4b4);st32(0xa76d54,0x3f800000);st32(0xa76d58,0x3f800000);
        st32(0xa7a764,128);st32(0xa7a768,128);st32(0xa7a774,128);
        at1_font_source::numbers(c);
        check(draws.size()==digits.size() && c.r[23].w[0]==digits.size());
        for(unsigned i=0;i<digits.size();++i) {
            const auto &draw=draws[i];
            check(draw.vertices[0].x==(1728+416+30*i)*16 && draw.vertices[0].y==(1824+125)*16);
            check(draw.vertices[1].x==draw.vertices[0].x+30*16 && draw.vertices[1].y==draw.vertices[0].y+36*16);
            check((draw.vertices[0].rgba>>24)==96);
            if(caller!=0x307a58) {check(!draw.paint);continue;}
            check(draw.paint && draw.paint->texture==charge_atlas);
            check(draw.paint->uv[0]/64==1+digits[i]%4*31 && draw.paint->uv[1]/64==1+digits[i]/4*38);
            check(draw.paint->uv[2]-draw.paint->uv[0]==30*64 && draw.paint->uv[3]-draw.paint->uv[1]==36*64);
        }
        check(charge_atlas_uploads==1);
    };
    run(0x307a58);
    run(0x307b28);
    auto wrong_charge=prepare_charge(0x4a80e8,0x307a28,16);caption_aot::native_stretched(wrong_charge);
    check(draws.size()==1 && !draws[0].paint);
    for(unsigned bad:{1u,2u,3u}) {
        ++cases;auto c=prepare(0x4a39a8,0,128,bad);caption_aot::native(c);
        check(draws.size()==1 && !draws[0].canvas);
    }
    const auto retained=canvases.front();std::memset(g_spr,0,kScratchpadSize);st32(0x4a39a8,0);
    check(retained.caption && retained.caption==canvases.front().caption && retained.source_paint==canvases.front().source_paint);
    auto invalid=retained;invalid.source_paint->x1=invalid.source_paint->x0;check(!at1::native_ui::valid(invalid));
    invalid=retained;invalid.source_paint->opacity=129;check(!at1::native_ui::valid(invalid));
    std::printf("NATIVE_CAPTION_SOURCE PASS cases=%u checks=%u native_source=retail_oracle scratch_writes=0 font_pixels=controlled_fixture\n",cases,checks);
}catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
