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
enum class PlateLayout { title_only, inn_and_camp };
struct Page { std::uint64_t rgb; unsigned topic; PlateLayout layout=PlateLayout::title_only; };
// FNV-1a over the native IDEC RGB macroblock order. At the retail still entry
// the IPU uses its reset-default MPEG intra matrix, not the flat SETIQ matrix
// of the synthetic DMA test. HELP14_06 and HELP15_06 share one decoded plate.
inline constexpr Page pages[]{
    // HELP01
    {0x6eb69add78dbf4c4ull,0},{0xe9ba3cd2455e4106ull,0},{0xa68d614c49e327e6ull,0},
    {0x8708a74ed4663339ull,0},{0xcb74a6cec43be7c4ull,0},
    // HELP02
    {0xe6f852ac7834ea10ull,1},{0x89d32ddcfc3522fbull,1},{0x1d3fe2fe5d94b0c3ull,1},
    {0x2ded3b8f7e188a4full,1},{0x21d7fcbc8c96de00ull,1},{0xcb8611884b163614ull,1},
    {0xed36afba563db929ull,1},{0x7feb7427ed524c77ull,1},
    // HELP03
    {0xf2398abe4c9f650bull,2,PlateLayout::inn_and_camp},{0x061ca89c38c50d42ull,2},{0x4becd044c8863a90ull,2},
    {0x162c53e786d60a9eull,2},{0x996df9c1539e6b9cull,2},{0xef6ca0c0369192c1ull,2},
    {0xf377afb2a65f2a85ull,2},{0x5df820613737fac0ull,2},{0xf77f6a38b2c4b6eaull,2},
    // HELP04
    {0xd0f94d5e92601e26ull,3},{0x2a3b0df394a9b74bull,3},{0x866b8e4c09532091ull,3},
    {0x4b4666e284e5a3bcull,3},{0x778f48f9ad5b8e76ull,3},
    // HELP05
    {0x50862804b93350b5ull,4},{0x6a78f016385e382cull,4},{0xb61fdbf2a263c791ull,4},
    {0x3a215f04269bb359ull,4},{0x8814434db608a6c6ull,4},{0xccc171ccfaff64eeull,4},
    // HELP06
    {0xd0d9e7bca8116681ull,5},{0x37966d46523056dbull,5},{0x4115590e01c7b0deull,5},
    {0x76350a6a2d1ba976ull,5},{0xd9cea95eeb528548ull,5},{0x02ba0997828cd0bfull,5},
    {0xba3d559b31a92178ull,5},{0x0c7a7b612639eb83ull,5},{0x47d950a39c5a16a1ull,5},
    {0xd2d99d9c51865f9eull,5},
    // HELP07
    {0x537af5a45ff9562cull,6},{0xebd09896e58ffe46ull,6},{0xd0f8aaca2cb136afull,6},
    {0xbe94c7ba64a9e76full,6},{0xd248b78a4c9c1fd8ull,6},{0x4271c4f45e8524fbull,6},
    {0x7b5a02cc8abfd968ull,6},{0xc113a58e45eedd28ull,6},{0xed09634d9c226e23ull,6},
    {0xc1acaf3f3f63d26eull,6},
    // HELP08
    {0xa0ee0b1626b8176dull,7},{0x1721b92360366febull,7},{0x3aae998a3b176981ull,7},
    // HELP09
    {0xe39c6ff6b43f0355ull,8,PlateLayout::inn_and_camp},{0x2b24c43ff032ea09ull,8},{0xcc6b260a66ff038eull,8},
    {0xf77b032de038c8eeull,8},{0x930c6455e1183587ull,8},{0xf52f5dc737ce4f0dull,8},
    {0x48c7021a5894f715ull,8},{0x61126098cd6697ceull,8},{0x1baae27cec720fa8ull,8},
    {0x587b5e1e2060d190ull,8},{0x45472726cef79833ull,8},{0x90630315459a601full,8},
    // HELP10
    {0x821f2b5be997ec2dull,9},{0x9d90dfd227d42fd3ull,9},{0x9344ad7c566885e0ull,9},
    {0x2aade002a2dfb04full,9},{0x65e0bd99ed2cbe22ull,9},
    // HELP11
    {0xaec686dd786758b0ull,10},{0x143494b324126985ull,10},{0x91d605385f045ba1ull,10},
    {0x5d4b91c1fa1f5862ull,10},{0x6e5d2574079cdbfeull,10},{0xa8433dab00a35f84ull,10},
    {0xa12d2dca87e6cc36ull,10},{0xb2d393cb73dd04d6ull,10},{0xd19e5d157da117b9ull,10},
    // HELP12
    {0xdd94a59c5fed3127ull,11},{0xb00058e771a74f61ull,11},{0x7029609b0c25f813ull,11},
    // HELP13
    {0x34d3ce8f1c411879ull,12},{0xe971d94e3618d15full,12},{0xeeb85ee5007d46c1ull,12},
    {0x96b6633a465e9b4aull,12},{0x708e775dc351996dull,12},{0x43ca964f2d314939ull,12},
    {0x386077452666d21full,12},{0x3128f785bf8219a9ull,12},{0xcf7d28a15775d4f5ull,12},
    {0x76d9565598063e8eull,12},{0x104b3351da1c5852ull,12},
    // HELP14
    {0x0200fa4aea95235eull,13},{0x282b82248becb270ull,13},{0x57665c01e492fc93ull,13},
    {0x587f8c822b243eceull,13},{0xa1a49ab0d51abdddull,13},{0x4285ce6be3538872ull,13},
    // HELP15
    {0x12d346df6095a555ull,14},{0x6a8438d4921af119ull,14},{0x6f9b6f2b615059cbull,14},
    {0xa0ed0cd92deb8d1dull,14},{0x6a7c7c4a50ba95b7ull,14},{0x7dfa6de31bc6f366ull,14},
    {0x0ce3378033770aceull,14},{0x8181d97fcdb8c5a7ull,14},{0x1b92c9cc66fa9fd7ull,14},
    {0x5395abfb76bf2665ull,14},{0x2aed93c524509e88ull,14},{0x0f85f9c804fbde58ull,14},
    {0xc43938f8a8a98af2ull,14},{0x2142d48068bc385cull,14},{0x5bf68a6140529c0eull,14},
    // HELP16
    {0x251051d80b890788ull,15},{0xee5460d5dd45fcc2ull,15},{0xb1a91d2affe123aaull,15},
    {0xa497ae48d699c87bull,15},{0x7aa5ff2ffce41b10ull,15},{0x4e14353de4fdfdbbull,15},
    {0xc964bbf6193db7f0ull,15},{0x8600f04be16eaaaeull,15},
};

inline constexpr auto topics=at1_help_layout::sections.front();
inline std::array<unsigned,topics.topics> headings{};
inline bool bound{};
inline void bind_titles(std::span<const std::uint8_t> elf) {
    bound=false;
    for(unsigned i=0;i<headings.size();++i) {
        const auto va=topics.row(i,0)-8;
        const auto source=detail::word(elf,RetailElf::file_offset+(va-RetailElf::guest_base));
        headings[i]=source;
        bound|=detail::indexed_row(detail::state.static_sources,source)!=detail::state.targets.size();
    }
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
inline void paint_page(unsigned rgb,const Page &page,std::u32string_view label) {
    if(label.empty())return;
    std::array<Panel,3> panels{};
    unsigned count=0;
    try {
        // Keep the frame edge at y=57 and printed page counter at y=50.
        panels[count++]=prepare(248,15,344,35,{4,15,52},label,true);
        if(page.layout==PlateLayout::inn_and_camp) {
            panels[count++]=prepare(132,70,126,37,{51,59,132},U"Гостиница");
            panels[count++]=prepare(396,70,114,37,{104,46,141},U"Лагерь");
        }
    } catch(const std::runtime_error &) {
        return; // unavailable glyph: retain the entire original page
    }
    for(unsigned i=0;i<count;++i)paint(rgb,panels[i]);
}
inline void paint_page(unsigned rgb,const Page &page) { paint_page(rgb,page,title(page.topic)); }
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
