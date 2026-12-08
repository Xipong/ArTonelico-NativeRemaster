#include "at1_name_text.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_native_ui.hpp"
#include "source_memory_revision.hpp"
#include "at1_ui_text.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1_name_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t panel=0x4177b0, record=panel+96, sprite=0x40ff80;
constexpr std::uint32_t fixed_panel=0x4179f0, fixed_record=fixed_panel+192;
constexpr std::uint32_t panel_table=0x58efe0, name_frame=panel+48;
constexpr int fixed_name_x=159,fixed_name_y=17,fixed_name_right=293;
constexpr std::uint32_t slot_base=0xc3fb98;
constexpr std::uint32_t child_frame_bytes=2224;
// Parallel table indices are not inferred from 185120's eight-entry getter.
// The actual selected retail TIM crops independently establish these identities;
// the test receipt binds their bytes, texture registry and original name records.
constexpr std::uint32_t names[][2]={{1,0x9b1ca0},{2,0x9b1cb0},{3,0x9b1cb8},
    {4,0x9b1cc0},{5,0x9b1cd0},{6,0x9b1ce0},{7,0x9b1cf0},{8,0x9b1d20},
    {9,0x9b1d00},{10,0x9b1d28},
    {49,0x9b2230}}; // AT_NAME05, Event/8.evd:dialogue/13
// Dominant interior RGB555 entries in the independently pinned actual TIM
// crops, not C-string-table order or a global font CLUT. Bit15 is TIM STP.
constexpr std::uint16_t fills[]={0x1918,0x5138,0x592e,0x2a26,0x09f8,
    0x2a26,0x592e,0x5138,0x65a6,0x39ce,0x09f8};
struct CampaignName {std::uint32_t id;std::uint16_t fill;std::u32string_view text;};
// Japanese retail sprite IDs, bound to the localized atlas rectangles. The
// eleven binary UI package rows above remain supplied by their editable pool.
constexpr CampaignName campaign_names[]={
    {11,0x592e,U"Рилура"},
    {12,0x65a6,U"Спика"},
    {13,0x1918,U"Мэймэй"},
    {14,0x39ce,U"Хорай: погружения"},
    {15,0x39ce,U"Курай: погружения"},
    {16,0x39ce,U"Борд"},
    {17,0x592e,U"Аяно"},
    {18,0x39ce,U"Флаут"},
    {19,0x65a6,U"Тастиэра"},
    {20,0x592e,U"Отец Фальс"},
    {22,0x39ce,U"Искатель приключений"},
    {23,0x1918,U"Девочка"},
    {24,0x39ce,U"Старик"},
    {25,0x39ce,U"Старик"},
    {26,0x39ce,U"Зритель"},
    {27,0x39ce,U"Стражник"},
    {28,0x39ce,U"Стражник A"},
    {29,0x39ce,U"Стражник B"},
    {30,0x39ce,U"Стражник C"},
    {31,0x39ce,U"Рыцарь церкви A"},
    {32,0x09f8,U"Рыцарь церкви B"},
    {33,0x39ce,U"Рыцарь церкви C"},
    {34,0x09f8,U"Горничная"},
    {35,0x09f8,U"Чудовище"},
    {36,0x39ce,U"Девушка"},
    {37,0x39ce,U"Девушка"},
    {38,0x09f8,U"Девушка"},
    {39,0x09f8,U"Девушка"},
    {40,0x09f8,U"Нарл"},
    {41,0x09f8,U"Женщина"},
    {42,0x09f8,U"Женщина"},
    {43,0x09f8,U"Дяденька"},
    {44,0x09f8,U"Дяденька"},
    {45,0x09f8,U"Мужчина"},
    {46,0x09f8,U"Рыцарь Элемии A"},
    {47,0x09f8,U"Рыцарь Элемии B"},
    {48,0x09f8,U"Профессор Почома"},
    {50,0x09f8,U"Сообщение"},
    {51,0x09f8,U"Командир Тэнпы"},
    {52,0x2a26,U"Воин теру"},
    {53,0x09f8,U"Донсукэ"},
    {54,0x5138,U"Хама"},
    {55,0x2a26,U"???"},
    {56,0x09f8,U"Авиамеханик A"},
    {57,0x39ce,U"Тень Мир"},
    {58,0x1918,U"Рейзард"},
    {59,0x1918,U"Гарцберн"},
    {61,0x1918,U"Горожанин"},
    {62,0x1918,U"Старик"},
    {63,0x1918,U"Старушка"},
    {64,0x1918,U"Женщина"},
    {65,0x1918,U"Мужчина"},
    {66,0x1918,U"Парень"},
    {67,0x1918,U"Девушка"},
    {68,0x1918,U"Рыцарь"},
    {69,0x1918,U"Рыцарь Элемии"},
    {70,0x1918,U"Кайэль"},
    {71,0x1918,U"Жрица теру"},
    {72,0x1918,U"Администратор"},
    {73,0x1918,U"Дитя Света"},
    {74,0x39ce,U"Мир"},
    {75,0x65a6,U"Канадэ"},
    {76,0x65a6,U"Оружейник Платины"},
    {77,0x65a6,U"Лавка Платины"},
    {78,0x65a6,U"Кристаллы Платины"},
    {79,0x65a6,U"Трактир Платины"},
    {80,0x65a6,U"Курай: погружения"},
    {81,0x65a6,U"Лавка Немо"},
    {82,0x1918,U"Оружейник Немо"},
    {83,0x65a6,U"Синрай: погружения"},
    {84,0x65a6,U"Трактир Немо"},
    {85,0x2a26,U"Лавка Светлячков"},
    {86,0x2a26,U"Трактир Светлячков"},
    {87,0x2a26,U"Погружения у Светлячков"},
    {88,0x65a6,U"Мастер карт"},
    {89,0x65a6,U"Авиамеханик B"},
    {90,0x5138,U"Маленькая Миша"},
    {91,0x65a6,U"Лавка Карулу"},
    {92,0x65a6,U"Трактир Карулу"},
    {93,0x5138,U"Трактирщик Им-Фэны"},
    {94,0x5138,U"Магазин магии Им-Фэны"},
    {95,0x5138,U"Сувениры Платины"},
    {96,0x2a26,U"Лавка у причала"},
    {97,0x5138,U"Мелочи у теру"},
    {98,0x5138,U"Огненный шар"},
    {99,0x5138,U"Прэймеа"},
    {100,0x5138,U"Кролик с часами"},
    {101,0x5138,U"Огненный страж"},
    {102,0x5138,U"Страж ветра"},
    {103,0x5138,U"Тепло жизни"},
    {104,0x5138,U"Обновление жизни"},
    {105,0x5138,U"???"},
    {106,0x5138,U"Кот-пылесос"},
    {107,0x65a6,U"Ундина"},
    {108,0x5138,U"Живительный душ"},
    {109,0x5138,U"Криникл"},
    {110,0x592e,U"Сильф"},
    {111,0x592e,U"Дракон"},
    {112,0x592e,U"Владыка мира теней"},
    {113,0x592e,U"Маленькая Орика"},
    {114,0x592e,U"Оружейник"},
    {115,0x592e,U"Крайс"},
    {116,0x592e,U"Ингрид"},
    {117,0x592e,U"Тилия"},
    {118,0x592e,U"Орика-ангел"},
    {119,0x592e,U"Орика-демон"},
    {120,0x592e,U"Рэй"},
    {122,0x592e,U"Официантка"},
    {123,0x592e,U"Орика"},
    {124,0x592e,U"Священник"},
    {125,0x592e,U"Учитель"},
    {126,0x592e,U"Хозяин лавки"},
    {127,0x592e,U"Виола"},
    {128,0x592e,U"Маюса"},
    {129,0x592e,U"Миша-ниндзя"},
    {130,0x592e,U"Миша в ципао"},
    {131,0x592e,U"Торговец с ярмарки"},
    {132,0x592e,U"Лайнер"},
    {133,0x592e,U"Рэйра"},
    {134,0x592e,U"Старшая сестра"},
    {135,0x592e,U"Мама"},
    {136,0x592e,U"Тануки"},
    {137,0x592e,U"Хана"},
    {138,0x592e,U"Эликсир блаженства"},
    {139,0x592e,U"Эликсир"},
    {140,0x2a26,U"Эликсир Персикового рая"},
    {141,0x592e,U"Миша в доспехах"},
    {142,0x592e,U"Мехакролик с часами"},
    {143,0x592e,U"Сюратэн"},
    {144,0x592e,U"Отец"},
    {145,0x592e,U"Дух льда"},
    {146,0x2a26,U"Ледяная защита"},
    {147,0x2a26,U"Загадка"},
    {148,0x2a26,U"Защита ветра"},
    {149,0x2a26,U"Якуан"},
    {150,0x2a26,U"Защита от молний"},
    {151,0x2a26,U"Риситэн"},
    {152,0x2a26,U"Идатэн"},
    {153,0x2a26,U"Бог смерти"},
    {154,0x5138,U"Айзель"},
    {155,0x65a6,U"Дуглас"},
    {156,0x65a6,U"Лувен"},
    {157,0x65a6,U"Юрика"},
    {158,0x39ce,U"Кошка"},
    {159,0x2a26,U"Юноша"},
    {160,0x39ce,U"Чужеземец"},
    {161,0x39ce,U"Мальчик"},
    {162,0x39ce,U"Корова"},
    {163,0x39ce,U"Курица"},
    {164,0x39ce,U"Староста"},
    {165,0x39ce,U"Вирус"},
};
std::uint8_t tint(std::uint16_t fill,unsigned channel) {
    // The source material uses 128 as unity; round the selected RGB555 channel.
    return std::uint8_t((((fill>>(channel*5))&31)*128+15)/31);
}
// Actual producer, list caller, type-dispatch, type15 constructor, text consumer.
constexpr std::uint32_t words[][2] = {
    {0x13ffb4,0x25efffff}, {0x13ffb8,0xa5cf0068},
    {0x140064,0x862f001a}, {0x140098,0x962f001a}, {0x1400c0,0xa5cf00c8},
    {0x140188,0x822f0002}, {0x1401e8,0x8de50000},
    {0x1401e4,0x0c046418}, {0x119060,0x27bdfff0},
    {0x119074,0x0c0458ec}, {0x1163ec,0x0c045962},
    {0x116588,0x27bdf750}, {0x117164,0x8eaf0018},
    {0x117da4,0x8eaf0010}, {0x117da8,0x000f7900}, {0x117dac,0xafaf06a8},
    {0x116510,0x27bdffe0}, {0x117638,0x0c04c8cf},
    {0x11763c,0x00000000}, {0x117640,0x10000668}, {0x117644,0x8eaf001c},
    {0x13233c,0x27bdf790}, {0x131440,0x27bdffe0},
    {0x968110,0x118b58}, {0x96814c,0x117164},
    // The style-1 chrome is three fixed crops from AT_WINDOW1_1 (texture 43).
    {0x410cf0,0x0000002b}, {0x410cf4,0x00970000}, {0x410cf8,0x009800b6},
    {0x410cfc,0x000000b7}, {0x410d00,0x00000000},
    {0x410d04,0x0098002b}, {0x410d08,0x00ff0000}, {0x410d0c,0x00680021},
    {0x410d10,0x00000022}, {0x410d14,0x00000000},
    {0x410d18,0x00b4002b}, {0x410d1c,0x00ff0023}, {0x410d20,0x004c004a},
    {0x410d24,0x00000028}, {0x410d28,0x00000000},
};
struct Name {
    std::uint32_t id{},source{};
    std::uint16_t fill{};
    mutable bool reported{};
    Bytes original,image;
    std::u32string text;
};
struct State {
    bool attempted{},configured{};at1_text::Mode mode=at1_text::Mode::observe_only;
    std::vector<Name> rows;
} state;
Counters stats;
struct FrameWidth {
    std::uint32_t stack{},slot{},context{},x16{},y16{};
    int extra_right{};
};
FrameWidth frame_width;
void require(bool yes,const char *why) {if(!yes)throw std::runtime_error(why);}
bool span(std::uint32_t a,std::size_t n) {return a>=0x100000 && n<=kRamSize && a<=kRamSize-n;}
bool equal(std::uint32_t a,std::span<const std::uint8_t> b) {
    return span(a,b.size()) && std::equal(b.begin(),b.end(),ram_access_range(a,b.size()));
}
std::uint32_t word(std::span<const std::uint8_t> b,std::size_t p) {
    require(p<=b.size()&&b.size()-p>=4,"truncated name package/ELF");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
std::size_t elf_offset(std::span<const std::uint8_t> e,std::uint32_t va,std::size_t n) {
    const auto ph=word(e,28);require(e.size()>=52 && e[42]==32 && !e[43],"name ELF32 program headers");
    const auto count=e[44]|(unsigned(e[45])<<8);unsigned hits=0;std::size_t out=0;
    for(unsigned i=0;i<count;++i) {
        const auto at=std::size_t(ph)+32*i;if(word(e,at)!=1)continue;
        auto off=word(e,at+4),base=word(e,at+8),size=word(e,at+16);
        if(va>=base && std::uint64_t(va)+n<=std::uint64_t(base)+size) {++hits;out=off+va-base;}
    }
    require(hits==1 && out<=e.size() && n<=e.size()-out,"name ELF PT_LOAD mapping");return out;
}
Bytes read(const std::filesystem::path &p) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open name UI package");
    auto n=f.tellg();require(n>0 && std::uint64_t(n)<=at1_ui_text::package_max_bytes,"name UI package size");
    Bytes b(static_cast<std::size_t>(n));f.seekg(0);f.read(reinterpret_cast<char*>(b.data()),n);
    require(bool(f),"truncated name UI package");return b;
}
char32_t scalar(std::uint16_t pair) {
    if(pair>=0xf040 && pair<=0xf09f && pair!=0xf07f)return 0x20+pair-0xf040-(pair>0xf07f);
    for(char32_t c=0x410;c<=0x44f;++c)if(at1_text::russian_cp932(c)==pair)return c;
    for(auto c:{char32_t(0x401),char32_t(0x451)})if(at1_text::russian_cp932(c)==pair)return c;
    return 0;
}
bool resident() {
    namespace revision=source_memory_revision;
    static revision::CachedCheck proof;
    const bool immutable=proof.matches(revision::revision(ram_identity(),revision::Proof::speaker_name),[]{
        for(const auto &w:words)if(ld32(w[0])!=w[1])return false;
        for(const auto &row:state.rows)
            if((row.source && !equal(row.source,row.original)) || !equal(sprite+(row.id-1)*20,row.image))return false;
        return true;
    });
    return immutable;
}
}
bool configure(const std::filesystem::path &package,const at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error,bool campaign) {
    const auto elf=source_elf.bytes();
    error.clear();if(state.attempted){error="name configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"name mode");
        require(source_elf.supported(),"actual name ELF hash drift");
        require(at1_ui_text::cold_name_source(package,mode,font),"configure the same UI package before names");
        for(const auto &w:words)require(word(elf,elf_offset(elf,w[0],4))==w[1],"name source instruction/data drift");
        const auto append=[&](Name row) {
            const auto va=sprite+(row.id-1)*20;
            auto so=elf_offset(elf,va,20);
            row.image.assign(elf.begin()+so,elf.begin()+so+20);
            namespace rev=source_memory_revision;
            require((!row.source || rev::covers_data(rev::Proof::speaker_name,row.source,row.original.size())) &&
                    rev::covers_data(rev::Proof::speaker_name,va,row.image.size()),
                    "name immutable source invalidation coverage");
            state.rows.push_back(std::move(row));
        };
        state.mode=mode;
        if(mode==at1_text::Mode::present && !font.proportional)return true;
        for(unsigned i=0;i<std::size(names);++i) {
            Name row;row.id=names[i][0];row.source=names[i][1];row.fill=fills[i];
            const auto admitted=at1_ui_text::cold_name_row(row.source);
            if(!admitted)continue;
            auto off=elf_offset(elf,row.source,1);
            for(unsigned j=0;j<128 && off+j<elf.size();++j){row.original.push_back(elf[off+j]);if(!elf[off+j])break;}
            require(row.original.size()>1 && row.original.back()==0,"name original C-string bounds");
            require(admitted->format==0 && std::ranges::equal(row.original,admitted->original),"name source row identity");
            const auto target=admitted->target;
            if(std::ranges::equal(row.original,target))continue;
            require(target.size()>1 && target.back()==0 && target.size()%2==1,"name ordinary target bounds");
            for(std::size_t j=0;j+1<target.size();j+=2) {
                const auto c=scalar(std::uint16_t(target[j]*256+target[j+1]));require(c!=0,"name target must contain only translated ordinary glyphs");
                row.text.push_back(c);
            }
            append(std::move(row));
        }
        if(campaign)for(const auto &name:campaign_names) {
            Name row;row.id=name.id;row.fill=name.fill;row.text=name.text;
            append(std::move(row));
        }
        state.configured=!state.rows.empty();
        return true;
    } catch(const std::exception &e) {error=e.what();state.configured=false;return false;}
}
bool configure(const std::filesystem::path &package,const std::filesystem::path &elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error,bool campaign) {
    try {auto bytes=read(elf);return configure(package,bytes,mode,font,error,campaign);}
    catch(const std::exception &e){error=e.what();return false;}
}
bool state_requires_cold_boot() {return state.configured;}
namespace {
using Edge=::at1::ui_coordinates::Edge;
struct Selection {
    const Name *name{};
    int x{},y{},extend_left{},extend_right{};
    Edge dock=Edge::center;
};
std::uint32_t dialogue_slot(std::uint32_t sp) {
    // 119060 allocates 16 bytes, then 1163b0 allocates 48 bytes. Both saved RAs
    // and the saved original r17=slot+16 authenticate the actual dialogue owner.
    if(!span(sp,64) || (sp&15) || ld32(sp+32)!=0x11907c || ld32(sp+48)!=0x1401ec || !resident())return 0;
    const auto s=ld32(sp+8)-16;
    if(s<slot_base || s>=slot_base+5*480 || (s-slot_base)%480 || ld16(s)==0xffff || ld16(s+28)!=100 ||
       ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000)return 0;
    return s;
}
bool ordinary_frame(unsigned width) {
    return width>=158 && width<=640 && ld32(name_frame)==0x410d80 && ld16(name_frame+4)==5 &&
        ld16(name_frame+6)==8 && ld32(name_frame+8)==0 && ld32(name_frame+12)==25 &&
        ld32(name_frame+16)==width-7 && ld32(name_frame+20)==27 && !ld32(name_frame+28);
}
bool fixed_backing() {
    constexpr std::uint32_t parts[][2]={{0x410cf0,0},{0x410d04,0x000a0098},{0x410d18,0x000a0100}};
    for(unsigned i=0;i<std::size(parts);++i) {
        const auto child=fixed_panel+(i+1)*48;
        if(ld32(child)!=parts[i][0] || ld32(child+4)!=parts[i][1] || ld32(child+8) ||
           ld32(child+12) || ld32(child+28))return false;
    }
    const auto text=fixed_panel+6*48;
    if(ld32(text+8)==0xffff)return true;
    constexpr std::uint32_t placeholder=0x94d290;
    return ld32(text)==0xc265b0 && ld32(text+4)==0x00140025 && ld32(text+8)==0 &&
        ld32(text+12)==15 && ld32(text+16)==0 && ld32(text+20)==21 && ld32(text+24)==placeholder &&
        ld16(placeholder)==0xa082 && !ld8(placeholder+2);
}
Selection select(std::uint32_t entry,std::uint32_t s) {
    if(!s || ld32(entry)!=sprite || ld32(entry+12)!=0)return {};
    const bool ordinary=entry==record;
    if(ld8(s+18)!=(ordinary?0:1) || ld32(panel_table+(ordinary?0:20))!=(ordinary?panel:fixed_panel))return {};
    const auto id=ld16(s+42);
    const auto selected=std::find_if(state.rows.begin(),state.rows.end(),[=](const auto &r){return r.id==id;});
    if(selected==state.rows.end() || ld32(entry+8)!=id-1u) return {};
    const int x=static_cast<std::int16_t>(ld16(entry+4)),y=static_cast<std::int16_t>(ld16(entry+6));
    if(!ordinary) {
        if(x!=fixed_name_x || y!=fixed_name_y || ld32(fixed_panel+16)!=470 || ld32(fixed_panel+20)!=100)return {};
        // The retail artwork has continuous high-alpha backing through x295
        // across the complete 24px slot. Leave three pixels before that edge.
        const int room=fixed_backing()?fixed_name_right-fixed_name_x-::at1::native_ui::speaker_box_width:0;
        return {&*selected,x,y,0,room};
    }
    const auto width=ld32(panel+16);
    if(y!=7 || width<137 || width>640 || (x!=21 && x!=int(width)-137)) return {};
    // The enabled name frame covers x=5..width-2 and y=8..35.
    const int extra=ordinary_frame(width)?int(width)-158:0;
    // The two minimum-size records share x=21; the speaker mode still
    // distinguishes their leading and trailing bearings.
    const auto dock=ld8(s+16)==1 ? Edge::end : Edge::start;
    return {&*selected,x,y,dock==Edge::end?extra:0,dock==Edge::start?extra:0,dock};
}

std::uint32_t name_rgb(const Name &name) {
    std::uint32_t color=0;
    for(unsigned ch=0;ch<3;++ch)color|=std::min(255u,(unsigned(tint(name.fill,ch))*255+64)/128)<<(8*ch);
    return color;
}

// Measure only the free portion to the right of the original chrome. Five
// stock tail records can occlude that strip. Any other template is foreign.
int free_frame_right(int original_right,int limit) {
    if(ld32(panel)!=0x410dd0 || ld32(panel+9*48) || ld16(panel+8*48+8)!=0xffff)return original_right;
    for(unsigned i=3;i<=7;++i) {
        const auto child=panel+i*48;
        if(ld32(child+8)==0xffff)continue;
        const auto material=i<=4?0x410d40u:i<=6?0x410d2cu:0x410d54u;
        const bool mirrored=i==4 || i==6;
        if(ld32(child)!=material || ld32(child+8) || ld32(child+12)!=(mirrored?3u:0u) ||
           (mirrored&&(ld32(child+16)||(ld32(0xa7a78c)&0x7fffffffu))) ||
           ld16(material+16) || ld16(material+18))return original_right;
        const int x=static_cast<std::int16_t>(ld16(child+4)),y=static_cast<std::int16_t>(ld16(child+6));
        const auto w=ld16(material+10),h=ld16(material+12);
        if(!w || w>640 || !h || h>448)return original_right;
        if(y<35 && y+h>7 && x+w>original_right)limit=std::min(limit,x);
    }
    return std::max(original_right,limit);
}
}

std::uint32_t frame_width_pixels(const Cpu &c,std::uint32_t original) {
    namespace coords=::at1::ui_coordinates::source;
    namespace ui=::at1::native_ui;
    if(c.r[21].w[0]!=name_frame)return original;
    frame_width={};
    if(!state.configured || state.mode!=at1_text::Mode::present || !ui::submitter.load() ||
       !at1_ui_text::label_font_ready() || c.r[28].w[0]!=0xa7ea70 || c.r[31].w[0]!=0x117d78)return original;
    const auto sp=c.r[29].w[0], context=c.r[23].w[0];
    if(!span(sp,child_frame_bytes+64) || (context&15) || !span(context,104) ||
       static_cast<std::int32_t>(ld32(context+100))<0 || ld64(sp+2216)!=0x1163f4)return original;
    const auto list=sp+child_frame_bytes, slot=dialogue_slot(list);
    const auto selection=select(record,slot);
    const auto width=ld32(panel+16);
    if(!selection.name || !ordinary_frame(width) || original!=width-7)return original;

    // The shifted renderer needs its own viewport reservation, made before
    // this list is read. Keep widths there within the established placement.
    const auto &shift=::at1::dialogue_scene::producer::open;
    if(shift.ticket.serial && shift.ticket.slot==slot && shift.draw_context==context)return original;

    const auto x16=c.r[22].w[0],y16=c.r[30].w[0];
    const auto origin_x=int(x16/16)-coords::gs_origin_x,origin_y=int(y16/16)-coords::gs_origin_y;
    if((x16&15) || (y16&15) || origin_x<0 || origin_x>=coords::width || origin_y<0 || origin_y>coords::height-35)return original;
    constexpr int safe_right=coords::width-::at1::dialogue_scene::edge_margin;
    const auto available=free_frame_right(int(width)-2,safe_right-origin_x)-int(width)+2;
    const auto opacity=ld8(0xc265dc);
    if(available<=0 || !opacity || opacity>128)return original;
    const auto &row=*selection.name;
    const int x=(origin_x+selection.x)*16,y=origin_y*16;
    const auto color=name_rgb(row);
    ui::Canvas scratch;
    bool width_exceeded=false;
    at1_ui_text::prepare_speaker_name(row.id,row.text,x,y,color,opacity,scratch,&width_exceeded,
        selection.extend_left,selection.extend_right,selection.dock);
    if(!width_exceeded)return original;
    const auto *canvas=at1_ui_text::prepare_speaker_name(row.id,row.text,x,y,color,opacity,scratch,nullptr,
        selection.extend_left,selection.extend_right+available,selection.dock);
    if(!canvas)return original;
    const int extra=canvas->x+int(canvas->width)+21-origin_x-int(width);
    require(extra>0 && extra<=available,"native name exceeds the reserved frame extension");
    frame_width={list,slot,context,x16,y16,extra};
    return original+unsigned(extra);
}

int draw_high(Cpu &c) {
    namespace ui = ::at1::native_ui;
    namespace coords = ::at1::ui_coordinates::source;
    constexpr unsigned caller=0x1163f4;
    if(state.mode!=at1_text::Mode::present) return 0;
    const auto entry=c.r[5].w[0],sp=c.r[29].w[0];
    if(entry==panel)frame_width={};
    if(!state.configured || (entry!=record && entry!=fixed_record) || c.r[31].w[0]!=caller)return 0;
    const auto enlarged=entry==record?std::exchange(frame_width,{}):FrameWidth{};
    const auto slot=dialogue_slot(sp);
    auto selection=select(entry,slot);
    const auto *row=selection.name;
    if(!row || c.r[28].w[0]!=0xa7ea70) return 0;
    const auto ctx=c.r[4].w[0];
    if((ctx&15) || !span(ctx,104) || static_cast<std::int32_t>(ld32(ctx+100))<0 ||
       c.r[4].d[0]!=c.r[19].d[0] || c.r[5].d[0]!=c.r[16].d[0] ||
       c.r[6].d[0]!=c.r[18].d[0] || c.r[7].d[0]!=c.r[17].d[0]) return 0;
    const bool wider=enlarged.extra_right>0 && enlarged.stack==sp && enlarged.slot==slot && enlarged.context==ctx &&
        enlarged.x16==c.r[6].w[0] && enlarged.y16==c.r[7].w[0];
    if(wider)selection.extend_right+=enlarged.extra_right;
    const auto opacity=ld8(0xc265dc);
    if(!opacity) {c.pc=caller;return 2;}
    const auto x=std::int64_t(c.r[6].w[0])+(selection.x-coords::gs_origin_x)*16;
    const auto y=std::int64_t(c.r[7].w[0])+(selection.y-7-coords::gs_origin_y)*16;
    if(x<0 || x>=coords::width*16 || y<0 || y>=coords::height*16 || opacity>128) return 0;
    require(at1_ui_text::label_font_ready(),"native speaker font is unavailable");
    const auto rgb=name_rgb(*row);
    ui::Canvas scratch;
    bool width_exceeded=false;
    const auto *canvas=at1_ui_text::prepare_speaker_name(row->id,row->text,int(x),int(y),rgb,opacity,scratch,
        &width_exceeded,selection.extend_left,selection.extend_right,selection.dock);
    if(width_exceeded) {
        // This name still belongs to the source atlas. The fixed-size native
        // label is admitted only when the exact glyphs fit the authored box.
        if(!row->reported) {
            row->reported=true;
            std::fprintf(stderr,"[at1-name] speaker id=%u requires wider slot at 24px\n",row->id);
        }
        return 0;
    }
    require(canvas,"owned native speaker layout refused");
    const auto submit=ui::submitter.load();
    require(bool(submit),"owned native speaker renderer is unavailable");
    const auto density=canvas->raster_scale;
    const auto ink_x=canvas->x,ink_y=canvas->y;
    scratch.visual_owner={ui::VisualProducer::speaker_name,slot,entry};
    require(submit(std::move(scratch)),"owned native speaker submission refused");
    ++stats.matched;++stats.native_draws;
    if(wider) {
        ++stats.expanded_draws;
        if(stats.expanded_draws==1)
            std::fprintf(stderr,"[at1-name] expanded frame for speaker id=%u extra=%dpx\n",row->id,enlarged.extra_right);
    }
    if(!row->reported) {
        row->reported=true;
        std::fprintf(stderr,"[at1-name] native speaker id=%u density=%u at=%d,%d\n",
                     row->id,density,ink_x,ink_y);
    }
    c.pc=caller;
    return 2;
}

Counters counters(){return stats;}
void report(){std::fprintf(stderr,"[at1-name] matched=%llu native=%llu expanded=%llu candidate-style-0-1-ids=%zu\n",
    static_cast<unsigned long long>(stats.matched),static_cast<unsigned long long>(stats.native_draws),
    static_cast<unsigned long long>(stats.expanded_draws),state.rows.size());}
}
