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
// The artist's large, outlined instructions live in the still, not in the
// captured UI. Half-open line extents exclude leaders, gauge rims and arrows.
enum Tone { blue, violet, pink, cyan, mint, emerald };
struct Legend {
    unsigned left,top,right,bottom;
    std::u32string_view text;
    Tone tone=blue;
};
using Legends=std::array<Legend,3>;
inline constexpr Legends inn_and_camp{{{132,70,258,107,U"Гостиница"},{396,70,510,107,U"Лагерь",violet}}};
inline constexpr Legends fatigue{{{198,287,320,319,U"Усталость"},{380,287,500,319,U"Мало MP",violet}}};
inline constexpr Legends recipe_card{{{242,245,398,265,U"Синтез C: Лечилка C",mint},
                                      {241,273,401,296,U"Карта рецепта",emerald}}};
struct Page { std::uint64_t rgb; unsigned topic; Legends legends{}; };
// FNV-1a over the native IDEC RGB macroblock order. At the retail still entry
// the IPU uses its reset-default MPEG intra matrix, not the flat SETIQ matrix
// of the synthetic DMA test. HELP14_06 and HELP15_06 share one decoded plate.
inline constexpr Page pages[]{
    // HELP01
    {0x6eb69add78dbf4c4ull,0,{{{339,248,543,281,U"Шкала встреч",violet}}}},
    {0xe9ba3cd2455e4106ull,0,{{{369,168,608,199,U"При ходьбе краснеет"}}}},
    {0xa68d614c49e327e6ull,0},
    {0x8708a74ed4663339ull,0,{{{358,168,606,199,U"Шкала опустеет"}}}},
    {0xcb74a6cec43be7c4ull,0,{{{62,74,268,106,U"Даже пустая шкала"},{363,154,559,186,U"на новой карте полна"}}}},
    // HELP02
    {0xe6f852ac7834ea10ull,1},{0x89d32ddcfc3522fbull,1},{0x1d3fe2fe5d94b0c3ull,1},
    {0x2ded3b8f7e188a4full,1,{{{189,204,372,233,U"Кристалл 1 ур.",violet},{189,233,372,261,U"в любое гнездо",violet}}}},
    {0x21d7fcbc8c96de00ull,1,{{{137,208,309,237,U"Кристалл 4 ур.",violet},{82,237,363,266,U"только в гнездо 4 ур.",violet}}}},
    {0xcb8611884b163614ull,1,{{{184,130,445,163,U"К обычному урону…",violet}}}},
    {0xed36afba563db929ull,1,{{{184,128,448,163,U"…плюс урон стихией!",violet}}}},
    {0x7feb7427ed524c77ull,1,{{{312,142,510,175,U"Усиление остаётся"}}}},
    // HELP03
    {0xf2398abe4c9f650bull,2,inn_and_camp},{0x061ca89c38c50d42ull,2},
    {0x4becd044c8863a90ull,2,{{{358,165,506,195,U"Кристалл грасно"}}}},
    {0x162c53e786d60a9eull,2},{0x996df9c1539e6b9cull,2},{0xef6ca0c0369192c1ull,2},
    {0xf377afb2a65f2a85ull,2},{0x5df820613737fac0ull,2,{{{354,190,495,224,U"Не хватает…"}}}},{0xf77f6a38b2c4b6eaull,2,recipe_card},
    // HELP04
    {0xd0f94d5e92601e26ull,3},{0x2a3b0df394a9b74bull,3},{0x866b8e4c09532091ull,3,recipe_card},
    {0x4b4666e284e5a3bcull,3},{0x778f48f9ad5b8e76ull,3},
    // HELP05
    {0x50862804b93350b5ull,4,{{{36,148,262,179,U"Резонансное поле",violet}}}},
    {0x6a78f016385e382cull,4,{{{161,94,340,135,U"Уровень вырос!",violet}}}},
    {0xb61fdbf2a263c791ull,4,{{{151,100,358,133,U"Ещё один уровень!",violet}}}},
    {0x3a215f04269bb359ull,4,{{{34,145,263,178,U"Но уровень падает…"}}}},
    {0x8814434db608a6c6ull,4,{{{138,121,328,155,U"Пока уровень высок…"}}}},
    {0xccc171ccfaff64eeull,4,{{{141,143,281,177,U"Мощный удар!",violet}}}},
    // HELP06
    {0xd0d9e7bca8116681ull,5,{{{240,267,395,297,U"Шкала гармонии",violet}}}},
    {0x37966d46523056dbull,5,{{{93,268,227,301,U"Шкала растёт!",pink}}}},
    {0x4115590e01c7b0deull,5,{{{278,268,405,301,U"Шкала падает"}}}},
    {0x76350a6a2d1ba976ull,5},
    {0xd9cea95eeb528548ull,5,{{{221,268,417,297,U"Гармония исчезла…"}}}},
    {0x02ba0997828cd0bfull,5,{{{34,119,221,152,U"С ростом уровня…",violet}}}},
    {0xba3d559b31a92178ull,5,{{{134,272,287,305,U"Атака выше!",pink},{372,272,509,305,U"Больше HP!"}}}},
    {0x0c7a7b612639eb83ull,5,{{{431,215,590,249,U"Шкала лимита",violet}}}},
    {0x47d950a39c5a16a1ull,5,{{{256,247,420,280,U"Уровень 2 и выше",violet}}}},
    {0xd2d99d9c51865f9eull,5,{{{274,253,422,287,U"Новая атака!",violet}}}},
    // HELP07
    {0x537af5a45ff9562cull,6,{{{242,104,448,134,U"У рейватейль нет",violet},{303,134,511,164,U"команды «Атака»",violet}}}},
    {0xebd09896e58ffe46ull,6},{0xd0f8aaca2cb136afull,6},{0xbe94c7ba64a9e76full,6},
    {0xd248b78a4c9c1fd8ull,6,{{{384,232,511,266,U"Заряд растёт",violet}}}},
    {0x4271c4f45e8524fbull,6},
    {0x7b5a02cc8abfd968ull,6,{{{354,93,500,125,U"Удар по врагу!",violet}}}},
    {0xc113a58e45eedd28ull,6,fatigue},
    {0xed09634d9c226e23ull,6,{{{318,120,534,153,U"Без MP песня сорвётся",violet}}}},
    {0xc1acaf3f3f63d26eull,6,{{{248,169,446,199,U"Запас вернёт отдых"},{256,199,491,227,U"в гостинице и лагере"}}}},
    // HELP08
    {0xa0ee0b1626b8176dull,7,{{{170,115,308,147,U"Синяя магия"}}}},
    {0x1721b92360366febull,7,{{{43,65,283,97,U"Спутник из песни"}}}},
    {0x3aae998a3b176981ull,7,{{{269,80,514,109,U"Пока звучит песня…"},{325,109,541,139,U"Лечение и усиление!"}}}},
    // HELP09
    {0xe39c6ff6b43f0355ull,8,inn_and_camp},{0x2b24c43ff032ea09ull,8},
    {0xcc6b260a66ff038eull,8,{{{246,243,590,273,U"На песню до 4 грасно",violet}}}},
    {0xf77b032de038c8eeull,8},{0x930c6455e1183587ull,8},
    {0xf52f5dc737ce4f0dull,8,{{{330,117,539,146,U"Четыре цвета грасно",violet}}}},
    {0x48c7021a5894f715ull,8},{0x61126098cd6697ceull,8},
    {0x1baae27cec720fa8ull,8,{{{112,182,373,211,U"В гнездо 1 ур. нельзя",violet}}}},
    {0x587b5e1e2060d190ull,8},{0x45472726cef79833ull,8},{0x90630315459a601full,8},
    // HELP10
    {0x821f2b5be997ec2dull,9,fatigue},{0x9d90dfd227d42fd3ull,9},
    {0x9344ad7c566885e0ull,9,{{{142,191,350,225,U"Выбор «Транквилити»",violet}}}},
    {0x2aade002a2dfb04full,9,{{{321,261,410,294,U"+MP",violet}}}},
    {0x65e0bd99ed2cbe22ull,9,{{{238,198,398,229,U"Песенный камень"}}}},
    // HELP11
    {0xaec686dd786758b0ull,10},{0x143494b324126985ull,10,{{{286,109,485,142,U"Салон погружений"}}}},{0x91d605385f045ba1ull,10},
    {0x5d4b91c1fa1f5862ull,10},{0x6e5d2574079cdbfeull,10,{{{97,270,325,302,U"Место события"}}}},{0xa8433dab00a35f84ull,10},
    {0xa12d2dca87e6cc36ull,10,{{{204,222,445,250,U"Нет DP? Неудача!"}}}},
    {0xb2d393cb73dd04d6ull,10,{{{169,193,308,222,U"Новая магия"},{169,222,477,249,U"для боя и путешествий"}}}},{0xd19e5d157da117b9ull,10},
    // HELP12
    {0xdd94a59c5fed3127ull,11},
    {0xb00058e771a74f61ull,11,{{{382,106,601,137,U"Опыт отряда",violet},{382,140,610,171,U"Наибольший урон"},{382,174,584,203,U"Макс. заряд песни",cyan}}}},
    {0x7029609b0c25f813ull,11,{{{336,225,497,256,U"У каждой свои DP"}}}},
    // HELP13
    {0x34d3ce8f1c411879ull,12,{{{323,101,469,135,U"Зелёная магия"}}}},{0xe971d94e3618d15full,12},{0xeeb85ee5007d46c1ull,12},
    {0x96b6633a465e9b4aull,12,{{{177,239,487,272,U"За стеной новый путь!"}}}},
    {0x708e775dc351996dull,12,{{{347,122,506,157,U"Восстановление"}}}},
    {0x43ca964f2d314939ull,12,{{{221,181,427,215,U"Смена: L1 или R1"}}}},
    {0x386077452666d21full,12},{0x3128f785bf8219a9ull,12,{{{195,236,466,270,U"Разбейте замок двери!"}}}},
    {0xcf7d28a15775d4f5ull,12,{{{222,236,422,270,U"Огнём по факелу…"}}}},
    {0x76d9565598063e8eull,12,{{{291,94,507,128,U"Огонь не поможет"}}}},
    {0x104b3351da1c5852ull,12,{{{322,99,480,134,U"Нужна молния!"}}}},
    // HELP14
    {0x0200fa4aea95235eull,13},{0x282b82248becb270ull,13},{0x57665c01e492fc93ull,13},
    {0x587f8c822b243eceull,13},{0xa1a49ab0d51abdddull,13,{{{240,171,488,203,U"Параметры костюма"}}}},
    {0x4285ce6be3538872ull,13,{{{260,263,481,295,U"В бою тот же костюм!"}}}},
    // HELP15
    {0x12d346df6095a555ull,14},{0x6a8438d4921af119ull,14,{{{144,142,339,178,U"Заряженная атака"}}}},
    {0x6f9b6f2b615059cbull,14,{{{145,208,270,243,U"Захват цели",violet}}}},
    {0xa0ed0cd92deb8d1dull,14},{0x6a7c7c4a50ba95b7ull,14},{0x7dfa6de31bc6f366ull,14},
    {0x0ce3378033770aceull,14,{{{247,102,451,129,U"Под защитой шкала"},{275,129,490,156,U"захвата синеет"}}}},
    {0x8181d97fcdb8c5a7ull,14},{0x1b92c9cc66fa9fd7ull,14},
    {0x5395abfb76bf2665ull,14},{0x2aed93c524509e88ull,14},
    {0x0f85f9c804fbde58ull,14,{{{414,145,505,179,U"Ур. 3",violet},{414,182,505,216,U"Ур. 2"}}}},
    {0xc43938f8a8a98af2ull,14,{{{224,94,491,127,U"Ранена и рейватейль!",violet}}}},
    {0x2142d48068bc385cull,14,{{{234,99,491,134,U"Ур. 3: защищают трое!",violet}}}},
    {0x5bf68a6140529c0eull,14,{{{136,264,419,298,U"Защита даёт гармонию!",violet}}}},
    // HELP16
    {0x251051d80b890788ull,15},{0xee5460d5dd45fcc2ull,15},{0xb1a91d2affe123aaull,15},
    {0xa497ae48d699c87bull,15},{0x7aa5ff2ffce41b10ull,15},{0x4e14353de4fdfdbbull,15},
    {0xc964bbf6193db7f0ull,15,{{{293,237,422,262,U"Тема беседы!"},{293,262,554,288,U"Не забудьте подобрать"}}}},
    {0x8600f04be16eaaaeull,15},
};

static_assert([] {
    for(const auto &page:pages)for(const auto &line:page.legends) {
        if(line.text.empty())continue;
        if(line.text.size()>21 || line.left+8>=line.right || line.top+20>line.bottom ||
           line.right>art::width || line.top<=57 || line.bottom+8>=art::height)return false;
        for(const auto &other:page.legends)
            if(&line!=&other && line.left<other.right && line.right>other.left &&
               line.top<other.bottom && line.bottom>other.top)return false;
    }
    return true;
}());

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
    at1_caption_image::Image ink;
    std::vector<std::array<std::uint8_t,3>> backing;
};
inline Panel prepare(unsigned x,unsigned y,unsigned w,unsigned h,std::array<unsigned,3> tint,
                     std::u32string_view label) {
    return {x,y,w,h,tint,at1_title_captions::make_image({label,std::min(w,256u),h,true},detail::label_font),{}};
}

// Reconstruct only the lettering within an authored callout. The bright fill
// and coloured outline share a high blue component. Include the two pixels
// around them affected by IPU chroma subsampling. Sample the untouched edges
// of the same column, across both lines when the original has no line gap.
inline Panel legend(unsigned rgb,const Legend &line,const Legends &lines) {
    constexpr unsigned colors[][3]={{70,65,215},{133,37,206},{181,29,181},{18,122,177},
                                     {188,252,226},{0,115,91}};
    const auto &t=colors[line.tone];
    auto p=prepare(line.left,line.top,line.right-line.left,line.bottom-line.top,{t[0],t[1],t[2]},line.text);
    const auto w=p.width,h=p.height,n=p.ink.scale;
    p.backing.resize(w*h);
    const auto indent=(w-std::min(w,256u))/2;
    std::vector<unsigned char> repair(w*h),glow(w*h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto src=rgb+art::offset(p.x+x,p.y+y);
        const auto b=ld8(src+2);
        const bool print=line.tone==mint ? ld8(src+1)<210 : b>145 && (b>ld8(src+1)+30 || b>ld8(src)+46 || b>205);
        unsigned a=0;
        if(x>=indent && x-indent<256)
            for(unsigned dy=0;dy<n;++dy)for(unsigned dx=0;dx<n;++dx)
                a+=p.ink.pixels[((y*n+dy)*p.ink.width+(x-indent)*n+dx)*4+3];
        if(!a && !print)continue;
        for(int dy=-3;dy<=3;++dy)for(int dx=-3;dx<=3;++dx) {
            if(x+dx>=w || y+dy>=h)continue;
            const auto i=(y+dy)*w+x+dx;
            const int d=dx*dx+dy*dy;
            if(print && d<=5)repair[i]=1;
            if(a && d<=10)glow[i]=std::max<unsigned>(glow[i],a*std::min(6,11-d)/(6*n*n));
        }
    }
    // At the centre of a tall stroke a single source column would stretch
    // grain, counters and edges into stripes. Use a triangular filter for
    // the base tone, and mirror only local high-frequency detail into it.
    for(unsigned x=0;x<w;++x) {
        unsigned top=p.y-1,bottom=p.y+h;
        for(const auto &other:lines)if(other.left<=p.x+x && p.x+x<other.right) {
            if(other.bottom==p.y)top=other.top-1;
            if(other.top==p.y+h)bottom=other.bottom;
        }
        const auto sample=[&](unsigned row,unsigned radius) {
            std::array<unsigned,3> sum{};
            unsigned weight=0;
            for(int dx=-int(radius);dx<=int(radius);++dx) {
                if(x+dx>=w)continue;
                const auto at=rgb+art::offset(p.x+x+dx,row);
                const auto k=radius+1-std::abs(dx);
                for(unsigned c=0;c<3;++c)sum[c]+=ld8(at+c)*k;
                weight+=k;
            }
            for(auto &c:sum)c/=weight;
            return sum;
        };
        const auto above=sample(top-1,9),below=sample(bottom+1,9);
        for(unsigned y=0;y<h;++y) {
            const auto i=y*w+x;
            const auto upper=p.y+y-top,lower=bottom-p.y-y;
            const auto sy=upper<lower ? top-1-upper%7 : bottom+1+lower%7;
            const auto at=rgb+art::offset(p.x+x,sy);
            const auto before=rgb+art::offset(p.x+x,sy-1),after=rgb+art::offset(p.x+x,sy+1);
            for(unsigned c=0;c<3;++c) {
                unsigned bg=ld8(rgb+art::offset(p.x+x,p.y+y)+c);
                if(repair[i]) {
                    const int base=int((above[c]*lower+below[c]*upper)/(bottom-top));
                    const int grain=ld8(at+c)-(ld8(before+c)+ld8(after+c))/2;
                    bg=std::clamp(base+std::clamp(grain,-22,22),0,255);
                }
                p.backing[i][c]=std::uint8_t((bg*(128-glow[i])+p.tint[c]*glow[i]+64)/128);
            }
        }
    }
    if(line.tone==mint) {
        // Dark ink on the recipe's pale name strip, unlike the white notes.
        for(std::size_t i=0;i<p.ink.pixels.size();i+=4)
            for(unsigned c=0;c<3;++c)p.ink.pixels[i+c]=255-p.ink.pixels[i+c];
    }
    return p;
}
inline void paint(unsigned rgb,const Panel &p) {
    // In the header mirror the unlettered rail on the left of the template,
    // preserving the frame lines and grain rather than covering them with a bar.
    // Downsample the title painter's straight 0..128 coverage in premultiplied
    // space; preserve the underlying alpha and mark only actual RGB writes.
    const auto &ink=p.ink;
    const auto n=ink.scale;
    const unsigned ink_width=std::min(p.width,256u);
    const bool header=p.backing.empty();
    const unsigned indent=(p.width-ink_width)/(header?1:2);
    const unsigned total=128*n*n;
    for(unsigned y=0;y<p.height;++y)for(unsigned x=0;x<p.width;++x) {
        std::array<unsigned,3> color{};
        unsigned alpha=0;
        if(x>=indent && x-indent<ink_width)
            for(unsigned dy=0;dy<n;++dy)for(unsigned dx=0;dx<n;++dx) {
                const auto i=((y*n+dy)*ink.width+(x-indent)*n+dx)*4;
                const auto a=ink.pixels[i+3];
                alpha+=a;
                for(unsigned c=0;c<3;++c)color[c]+=ink.pixels[i+c]*a;
            }
        const unsigned edge=std::min(x,p.width-x-1), vertical=std::min(y,p.height-y-1);
        std::array<std::uint8_t,3> pixel{};
        for(unsigned c=0;c<3;++c) {
            const unsigned v=p.tint[c];
            unsigned bg;
            if(header) {
                const auto mirror=std::min(x%240,239-x%240);
                const auto value=ld8(rgb+art::offset(p.x-1-mirror,p.y+y)+c);
                bg=std::min(255u,value+v*std::min(48u,edge)*std::min(15u,vertical)/720);
            } else bg=p.backing[y*p.width+x][c];
            pixel[c]=std::uint8_t((color[c]+bg*(total-alpha)+total/2)/total);
        }
        const unsigned address=rgb+art::offset(p.x+x,p.y+y);
        if(!std::equal(pixel.begin(),pixel.end(),ram_access_range(address,3)))
            copy_to_ram(address,pixel.data(),3);
    }
}
inline void paint_page(unsigned rgb,const Page &page,std::u32string_view label) {
    if(label.empty())return;
    std::array<Panel,1+std::tuple_size_v<Legends>> panels{};
    unsigned count=0;
    try {
        // Keep the frame edge at y=57 and printed page counter at y=50.
        panels[count++]=prepare(248,15,344,35,{4,15,52},label);
        for(const auto &line:page.legends)if(!line.text.empty())panels[count++]=legend(rgb,line,page.legends);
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
    const auto page=std::find_if(std::begin(pages),std::end(pages),[&](const Page &p){return p.rgb==hash;});
    if(page==std::end(pages))return;
    paint_page(rgb,*page);
}
}
