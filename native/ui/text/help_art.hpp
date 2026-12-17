#pragma once
// Help background lettering is baked into the IPU image. Bind to the entire
// decoded RGB resource, never the active scene, an item or the selected page.
#include "labels.hpp"
#include "../../at1_help_layout.hpp"
#include "../../at1_save_phase_art.hpp"
#include "../../at1_title_captions.hpp"
#include "../../at1_retail_elf.hpp"

namespace ps2::at1_ui_text::help_art {
namespace art=at1_save_phase_art;
struct Page { std::uint64_t rgb; unsigned topic; bool inn_and_camp{}; };
// FNV-1a, RGB in macroblock order as in Save/Load. HELP14_06 is the same
// image as HELP15_06 (the Guard heading); there are 125 distinct plates.
inline constexpr Page pages[]{
    // HELP01
    {0x73ccb6b39c2cb7a1ull,0},{0xeb3828138317b9f1ull,0},{0x6c789b5f2d93e568ull,0},
    {0x1efd87b3354e8579ull,0},{0x420a74894c9c2facull,0},
    // HELP02
    {0x4489c67d6058a5aaull,1},{0xaa227876054784b2ull,1},{0x775684b770c25c2aull,1},
    {0x5225b6033be6633bull,1},{0x1f990edbbdcdbda4ull,1},{0x878269ce57fe3f88ull,1},
    {0x78bd7be00d3b549dull,1},{0xf238d9de1cf71439ull,1},
    // HELP03
    {0x539d8d869c8d1ee3ull,2,true},{0x56dba41f5d2e9fc8ull,2},{0x1b44772c35e54bceull,2},
    {0x8757790fcdec4adfull,2},{0x1b87a7bf613a6210ull,2},{0x52b89a349664e078ull,2},
    {0x009d7224d82cd087ull,2},{0x1a0504b5c164681dull,2},{0x3ef0a18ca3391e35ull,2},
    // HELP04
    {0xc6f05c4158723e45ull,3},{0x1f973d497a98679eull,3},{0x744ec5b56dfaeff5ull,3},
    {0xa1dd13fd474ee088ull,3},{0x42174aa1f0fd4623ull,3},
    // HELP05
    {0x44d35179ad00c1d0ull,4},{0x2b45e90108dae6b2ull,4},{0x5209cc894f3a1392ull,4},
    {0xd2c91c1587459a12ull,4},{0x016d96e220b8b09bull,4},{0x76a1eed6a4410380ull,4},
    // HELP06
    {0xbf67daa923f00392ull,5},{0x018629c8be4cedfdull,5},{0xa5d4ad225594cc47ull,5},
    {0xfbed396071c66d9full,5},{0xf468e5edf633ab3bull,5},{0xcb49e9ce393a0a00ull,5},
    {0x655d39eb44d45dcaull,5},{0xf749741db5d37b59ull,5},{0xe09d7a43ebf96a29ull,5},
    {0x92427616368e85dcull,5},
    // HELP07
    {0x88dcd497d6f92f48ull,6},{0xaa2aa4295d16b095ull,6},{0x1a395b28900c902bull,6},
    {0xf5a9fb2afd62c8c9ull,6},{0xb917fff82ba08cc1ull,6},{0x163f20fdaed94651ull,6},
    {0xacabe75d9bce7e56ull,6},{0x66efce78318d6044ull,6},{0xd1df9d3142685467ull,6},
    {0x1128b224700609f4ull,6},
    // HELP08
    {0x3b36e08655043662ull,7},{0x3243e26dc1a5fd61ull,7},{0xc440ffca56758506ull,7},
    // HELP09
    {0x5562763514fc3749ull,8,true},{0x8b5097766f49997aull,8},{0x90f0da84da1710ccull,8},
    {0x48ec364e830fa534ull,8},{0x12172a70038c16f1ull,8},{0xe2a32efabda77ba5ull,8},
    {0x772f52f7bef2f0a6ull,8},{0x5ac4152d9354f0f8ull,8},{0xfa481e8b71775075ull,8},
    {0x5afbf818403edfaaull,8},{0x6de335db557f1530ull,8},{0xfc713f78d1ded84bull,8},
    // HELP10
    {0xbbdf8a2bacb562e2ull,9},{0xacd9d5931994d7f3ull,9},{0x3cf44d9ecfb7a233ull,9},
    {0xaea1e88d7d5ab1f2ull,9},{0x02852cb72dc8fbfcull,9},
    // HELP11
    {0x7a95861622435d1dull,10},{0xa3fa73ff4fb0caf1ull,10},{0x712f9a35e4241a24ull,10},
    {0x1a9c045e399aefc2ull,10},{0x54681b77e8f35a6full,10},{0xb1410ebc5a34f149ull,10},
    {0x6bacfc25cf51facbull,10},{0x764483a3c51925b9ull,10},{0x3c1c85641a6c2a58ull,10},
    // HELP12
    {0x114b6481e006c171ull,11},{0x9758758149d99633ull,11},{0x8b046db56d6300f6ull,11},
    // HELP13
    {0xaa1376ee06d4d002ull,12},{0x5508d6fe07fdaad8ull,12},{0x10fdd17c5303a2b8ull,12},
    {0x32299086597b9886ull,12},{0x17035fba3b0913f7ull,12},{0x7ebe6f2c7e33d887ull,12},
    {0x3045ba4f1ec295ecull,12},{0xafe8760b20f656d8ull,12},{0x8c48863f088f89b9ull,12},
    {0x199f1112067ceae2ull,12},{0x85f9597e7d747983ull,12},
    // HELP14
    {0x88755f44e500af7eull,13},{0xbe427242349c8bd2ull,13},{0x7081da9b68a647d8ull,13},
    {0xd0f8ca61ab39d750ull,13},{0xf68fdf9cb4c893c7ull,13},{0xda850aec8b8f986aull,13},
    // HELP15
    {0x1fa2569d50998a53ull,14},{0xd6dbbe052ece6c68ull,14},{0x5aa74a661d59bd92ull,14},
    {0xcf619338a7790063ull,14},{0xfcb3629e070be1daull,14},{0x48b8f915d33692a0ull,14},
    {0x01a8eae52dddac8full,14},{0x2643c612dd3d3f12ull,14},{0x1f0fdb7b74fd10feull,14},
    {0x0b62fb6040732b1dull,14},{0x9f4ac8140542c5cbull,14},{0x82814eb02428c06eull,14},
    {0xe5974aa39d6bcf3eull,14},{0x19105436f90d2d4bull,14},{0x9e4f24eee98aec9aull,14},
    // HELP16
    {0x5509323a0991ca9dull,15},{0x31a565609a4b9c57ull,15},{0x33efe48a5f783090ull,15},
    {0x10a4adfc2cd800acull,15},{0x91b0280dd0c40778ull,15},{0xb1fe3d2f503420e2ull,15},
    {0x792cb5a4a5edd005ull,15},{0x04b854584c0f49ebull,15},
};

inline constexpr auto topics=at1_help_layout::sections.front();
inline std::array<unsigned,topics.topics> headings{};
inline bool bind_titles(std::span<const std::uint8_t> elf) {
    bool found=false;
    for(unsigned i=0;i<headings.size();++i) {
        const auto va=topics.row(i,0)-8;
        const auto source=detail::word(elf,RetailElf::file_offset+(va-RetailElf::guest_base));
        headings[i]=source;
        found|=detail::indexed_row(detail::state.static_sources,source)!=detail::state.targets.size();
    }
    return found;
}

// Use the admitted Help heading, not a second copy of its translation. The
// artist titled topic 15 "Guard" instead of the list entry "Charged attack".
inline std::u32string title(unsigned topic) {
    if(topic>=headings.size() || ld32(topics.row(topic,0)-8)!=headings[topic])return {};
    const auto bytes=direct_layout_target(headings[topic]);
    if(bytes.size()<3 || !(bytes.size()&1) || bytes.size()>43)return {};
    std::u32string out;
    for(std::size_t p=0;p+1<bytes.size();p+=2) {
        const auto ch=at1_text::translated_glyph_scalar(std::uint16_t(bytes[p]*256+bytes[p+1]));
        if(!ch)return {};
        out.push_back(ch);
    }
    if(topic==14 && out==U"Заряженная атака")return U"Защита";
    return out;
}

struct Panel {
    unsigned x,y,width,height;
    std::array<unsigned,3> tint;
    bool header;
    at1_caption_image::Image ink;
};
inline Panel prepare(unsigned x,unsigned y,unsigned w,unsigned h,std::array<unsigned,3> tint,
                     std::u32string_view label,bool header=false) {
    return {x,y,w,h,tint,header,at1_title_captions::make_image({label,std::min(w,256u),h,true},detail::label_font)};
}
inline void paint(unsigned rgb,const Panel &p) {
    // In the header mirror the unlettered rail on the left of the template,
    // preserving the frame lines and grain rather than covering them with a bar.
    // Downsample the title painter's straight 0..128 coverage in premultiplied
    // space; preserve the underlying alpha and mark only actual RGB writes.
    const auto &ink=p.ink;
    const auto n=ink.scale;
    const unsigned ink_width=std::min(p.width,256u);
    const unsigned indent=p.width-ink_width;
    const unsigned total=128*n*n;
    for(unsigned y=0;y<p.height;++y)for(unsigned x=0;x<p.width;++x) {
        std::array<unsigned,3> color{};
        unsigned alpha=0;
        if(x>=indent)
            for(unsigned dy=0;dy<n;++dy)for(unsigned dx=0;dx<n;++dx) {
                const auto i=((y*n+dy)*ink.width+(x-indent)*n+dx)*4;
                const auto a=ink.pixels[i+3];
                alpha+=a;
                for(unsigned c=0;c<3;++c)color[c]+=ink.pixels[i+c]*a;
            }
        const unsigned edge=std::min(x,p.width-x-1), vertical=std::min(y,p.height-y-1);
        if(!p.header && edge+vertical<4)continue;
        std::array<std::uint8_t,3> pixel{};
        for(unsigned c=0;c<3;++c) {
            const unsigned v=p.tint[c];
            unsigned bg;
            if(p.header) {
                const auto mirror=std::min(x%240,239-x%240);
                const auto value=ld8(rgb+art::offset(p.x-1-mirror,p.y+y)+c);
                bg=std::min(255u,value+v*std::min(48u,edge)*std::min(15u,vertical)/720);
            } else {
                const bool rim=!edge || !vertical || edge+vertical==4;
                bg=rim?std::min(255u,v+76):v-v*y/(2*p.height);
            }
            pixel[c]=std::uint8_t((color[c]+bg*(total-alpha)+total/2)/total);
        }
        const unsigned address=rgb+art::offset(p.x+x,p.y+y);
        if(!std::equal(pixel.begin(),pixel.end(),ram_access_range(address,3)))
            copy_to_ram(address,pixel.data(),3);
    }
}
inline void paint_page(unsigned rgb,const Page &page) {
    const auto label=title(page.topic);
    if(label.empty())return;
    std::array<Panel,3> panels{};
    unsigned count=0;
    try {
        // Keep the frame edge at y=57 and printed page counter at y=50.
        panels[count++]=prepare(248,15,344,35,{4,15,52},label,true);
        if(page.inn_and_camp && (label==U"Грасмелк" || label==U"Установка")) {
            panels[count++]=prepare(132,70,126,37,{51,59,132},U"Гостиница");
            panels[count++]=prepare(396,70,114,37,{104,46,141},U"Лагерь");
        }
    } catch(const std::runtime_error &) {
        return; // unavailable glyph: retain the entire original page
    }
    for(unsigned i=0;i<count;++i)paint(rgb,panels[i]);
}
inline void localize(unsigned rgb) {
    if(!detail::state.configured || detail::state.mode!=at1_text::Mode::present ||
       !label_font_ready() || !art::decoded_frame(rgb))return;
    // Reject unrelated backdrops before scanning a whole frame. The first
    // RGB triplet is common to the outside edge of every retail Help plate.
    if(ld8(rgb)!=17 || ld8(rgb+1)!=14 || ld8(rgb+2)!=19)return;
    const auto hash=art::decoded_hash(std::span<const std::uint8_t,art::bytes>(
        ram_access_range(rgb,art::bytes),art::bytes));
    const auto page=std::find_if(std::begin(pages),std::end(pages),[&](Page p){return p.rgb==hash;});
    if(page==std::end(pages))return;
    paint_page(rgb,*page);
}
}
