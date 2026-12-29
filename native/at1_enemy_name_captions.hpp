#pragma once

#include "at1_caption_image.hpp"
#include "at1_native_ui.hpp"
#include "ps2/memory.hpp"
#include "ps2/gs_types.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace at1::enemy_name_captions {
inline constexpr std::uint32_t sprites=0x4a0568, name_widget=0x4a4fc8, letter_widget=0x4a5058;
inline constexpr std::uint32_t letter_sprites=0x49e840, list=0x4a4d88;
inline constexpr unsigned width_limit=96;
inline constexpr std::uint64_t image_owner=0xca15000000000000ull;

struct PreparedCaption {
    unsigned width{};
    ps2::at1_caption_image::PreparedImage image;
};

struct Caption {
    unsigned texture, x, y, width, height;
    std::u32string_view text;
};

// The combined 146-row Japanese retail table ends at 0x4a10d0.
// Empty entries use original artwork. A repeated UV can name several enemies.
inline constexpr std::array<Caption,146> captions{{
    // ENEMYNAME1
    {803, 0, 0, 29, 18, U"Пом"},
    {803, 0, 18, 65, 18, U"Каштановый пом"},
    {803, 0, 36, 57, 18, U"Персиковый пом"},
    {803, 0, 54, 53, 18, U"Пом из теста"},
    {803, 0, 72, 65, 18, U"Металлический пом"},
    {803, 0, 90, 78, 18, U"Призматический пом"},
    {803, 0, 108, 96, 18, U"Трио помов"},
    {803, 0, 126, 53, 18, U"Пом-гигант"},
    {803, 0, 144, 53, 18, U"Пом-малыш"},
    {803, 0, 162, 77, 18, U"Цветок-хула"},
    {803, 0, 180, 96, 18, U"Цветок-йодлер"},
    {803, 0, 198, 77, 18, U"Цветок-госпел"},
    {803, 0, 216, 96, 18, U"Цветок-обжора"},
    {803, 0, 234, 89, 18, U"Цветок-пушка"},
    {803, 128, 0, 96, 18, U"Цветок-гильотина"},
    {803, 128, 18, 77, 18, U"Суперцветок"},
    {803, 128, 36, 29, 18, U"Дикий пёс"},
    {803, 128, 54, 91, 18, U"Бешеный пёс"},
    {803, 128, 72, 91, 18, U"Свирепый волк"},
    {803, 128, 90, 96, 18, U"Ночной охотник"},
    {803, 128, 108, 96, 18, U"Странник тумана"},
    {803, 128, 126, 30, 18, U"Наёмник"},
    {803, 128, 144, 78, 18, U"Странств. мечник"},
    {803, 128, 162, 78, 18, U"Самурай"},
    {803, 128, 180, 28, 18, U"Мастер"},
    {803, 128, 198, 55, 18, U"Головорез"},
    {803, 128, 216, 96, 18, U"Мастер клинка"},
    {803, 128, 234, 66, 18, U"Охранник Тэнпы"},
    // ENEMYNAME2
    {804, 0, 0, 66, 18, U"Охранник"},
    {804, 0, 18, 66, 18, U"Боец спецоснащения"},
    {804, 0, 36, 77, 18, U"Крестоносец"},
    {804, 0, 54, 78, 18, U"Человек-тень"},
    {804, 0, 72, 90, 18, U"Специалист"},
    {804, 0, 90, 67, 18, U"Призрак жреца"},
    {804, 0, 108, 91, 18, U"Страж храма"},
    {804, 0, 126, 96, 18, U"Мастер храма"},
    {804, 0, 144, 91, 18, U"Фанатик"},
    {804, 0, 162, 66, 18, U"Апостол ереси"},
    {804, 0, 180, 78, 18, U"Дестроид"},
    {804, 0, 198, 53, 18, U"Ардра"},
    {804, 0, 215, 77, 18, U"Стервятник"},
    {804, 0, 234, 42, 18, U"Птица Рух"},
    {804, 128, 0, 52, 18, U"Гаруда"},
    {804, 128, 18, 73, 18, U"Битбол"},
    {804, 128, 36, 86, 18, U"Битбол (модификация)"},
    {804, 128, 54, 85, 18, U"Взрывное око"},
    {804, 128, 72, 85, 18, U"Гипербит"},
    {804, 128, 90, 96, 18, U"Огненный страж"},
    {804, 128, 108, 84, 18, U"Ледяной страж"},
    {804, 128, 126, 84, 18, U"Электрический страж"},
    {804, 128, 144, 96, 18, U"Страж ветра"},
    {804, 128, 162, 84, 18, U"Большой страж"},
    {804, 128, 180, 73, 18, U"Мать-бит"},
    {804, 128, 198, 86, 18, U"Мать-бит (мод.)"},
    {804, 128, 216, 96, 18, U"Звезда-спутник"},
    {804, 128, 234, 51, 18, U"Око бога машин"},
    // ENEMYNAME3
    {805, 0, 0, 30, 18, U"Тип 2"},
    {805, 0, 18, 30, 18, U"Тип 3"},
    {805, 0, 36, 30, 18, U"Без типа"},
    {805, 0, 54, 42, 18, U"Тип 28"},
    {805, 0, 72, 42, 18, U"Тип 48"},
    {805, 0, 90, 42, 18, U"Тип 88"},
    {805, 0, 108, 30, 18, U"Тип 0"},
    {805, 0, 126, 42, 18, U"Обратный тип 0"},
    {805, 0, 144, 18, 18, U"Ноль"},
    {805, 0, 162, 65, 18, U"Вайрм"},
    {805, 0, 180, 90, 18, U"Громовой вайрм"},
    {805, 0, 198, 78, 18, U"Адская буря"},
    {805, 0, 216, 65, 18, U"Мини-вайрм"},
    {805, 0, 234, 66, 18, U"Виверна"},
    {805, 128, 0, 62, 18, U"Эйрбарн"},
    {805, 128, 18, 96, 18, U"Пламенная слеза"},
    {805, 128, 36, 62, 18, U"Мини-барн"},
    {805, 128, 54, 61, 18, U"Огненный дракон"},
    {805, 128, 72, 61, 18, U"Ядовитый дракон"},
    {805, 128, 90, 74, 18, U"Рюдзин"},
    {805, 128, 108, 50, 18, U"Мини-дракон"},
    {805, 128, 126, 96, 18, U"Укротитель зверей"},
    {805, 128, 144, 96, 18, U"Владыка зверей"},
    {805, 128, 162, 96, 18, U"Мир зверей"},
    {805, 128, 180, 84, 18, U"Укротитель птиц"},
    {805, 128, 198, 84, 18, U"Владыка птиц"},
    {805, 128, 216, 85, 18, U"Мир птиц"},
    {805, 128, 234, 84, 18, U"Оператор мехов"},
    // ENEMYNAME4
    {806, 0, 0, 89, 18, U"Владыка мехов"},
    {806, 0, 18, 90, 18, U"Мир мехов"},
    {806, 0, 36, 78, 18, U"Бальтазар"},
    {806, 0, 54, 78, 18, U"Дельтаор"},
    {806, 0, 72, 91, 18, U"Иштамун"},
    {806, 0, 90, 78, 18, U"Мельхиор"},
    {806, 0, 108, 78, 18, U"Долмзейн"},
    {806, 0, 126, 78, 18, U"Балхаран"},
    {806, 0, 144, 53, 18, U"Каспар"},
    {806, 0, 162, 66, 18, U"Дасзарг"},
    {806, 0, 180, 77, 18, U"Мираклиос"},
    {806, 0, 198, 40, 18, U"Нё?"},
    {806, 0, 216, 64, 18, U"Нё-нё?"},
    {806, 0, 234, 52, 18, U"НЁ!?"},
    {806, 128, 0, 89, 18, U"Огромный нё?"},
    {806, 128, 18, 67, 18, U"Тип 1025"},
    {806, 128, 36, 96, 18, U"Аэрофорт-1"},
    {806, 128, 54, 96, 18, U"Автобластер"},
    {806, 128, 72, 68, 18, U""},
    {806, 128, 72, 68, 18, U""},
    {806, 128, 90, 54, 18, U"Икаруга-1"},
    {806, 128, 108, 68, 18, U""},
    {806, 128, 126, 68, 18, U""},
    {806, 128, 144, 70, 18, U""},
    {806, 128, 162, 53, 18, U"Флаут"},
    {806, 128, 180, 91, 18, U"Википедия"},
    {806, 128, 198, 71, 18, U""},
    {806, 128, 198, 71, 18, U""},
    {806, 128, 198, 71, 18, U""},
    {806, 128, 216, 78, 18, U"Отец Фальс"},
    {806, 128, 234, 90, 18, U"Борд Рейд"},
    {806, 128, 234, 90, 18, U"Борд Рейд"},
    {806, 128, 108, 68, 18, U""},
    {806, 128, 126, 68, 18, U""},
    {806, 128, 144, 68, 18, U""},
    // ENEMYNAME5
    {807, 0, 0, 73, 18, U"Слейпнир"},
    {807, 0, 18, 51, 18, U"Икаруга-2"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 36, 96, 18, U"Тень Мир"},
    {807, 0, 54, 54, 18, U"Дитя Света"},
    {807, 0, 72, 66, 18, U"Шурелия"},
    {807, 0, 90, 53, 18, U"Аятанэ"},
    {807, 0, 108, 29, 18, U"Асука"},
    {807, 0, 126, 78, 18, U"Страж"},
    {807, 0, 144, 30, 18, U"Тамаюра"},
    {807, 0, 162, 90, 18, U"Тастиэра"},
    {807, 128, 0, 73, 18, U"Зверь Серы"},
    {807, 128, 18, 62, 18, U"Птица Серы"},
    {807, 128, 36, 62, 18, U"Сердце Серы"},
    {807, 128, 54, 73, 18, U"Папипупепом"},
    {807, 128, 72, 85, 18, U"Рыцарь Ордена"},
    {807, 128, 90, 85, 18, U"Страж Ордена"},
    {807, 128, 108, 85, 18, U"Голова дракона"},
    {807, 128, 126, 96, 18, U"Волк-фантом"},
    {807, 128, 144, 50, 18, U"Томатный пом"},
    {807, 128, 162, 73, 18, U"Вожак Серы"},
}};

inline constexpr const Caption *caption(unsigned index) {
    return index<captions.size() && !captions[index].text.empty() ? &captions[index] : nullptr;
}

inline constexpr bool owns_widget(unsigned address) {
    return address==name_widget || address==letter_widget;
}

inline void trim_to_ink(native_ui::Canvas &canvas,unsigned original_width) {
    const unsigned scale=canvas.raster_scale, stride=canvas.width*scale;
    unsigned right=0;
    for (unsigned y=0;y<canvas.height*scale;++y)
        for (unsigned x=right;x<stride;++x)
            if (canvas.rgba[y*stride+x]>>24) right=x+1;
    const auto width=std::max(original_width,std::min(canvas.width,(right+scale-1)/scale+1));
    if (width==canvas.width) return;
    const auto next_stride=width*scale;
    for (unsigned y=1;y<canvas.height*scale;++y)
        std::copy_n(canvas.rgba.begin()+y*stride,next_stride,canvas.rgba.begin()+y*next_stride);
    canvas.rgba.resize(next_stride*canvas.height*scale);
    canvas.width=width;
}

inline bool same_sprite(unsigned sprite,const Caption &row) {
    const unsigned words[]={row.texture,row.x,row.y,row.x+row.width-1,row.y+row.height-1,
                            row.width,row.height,0,0,0};
    for (unsigned i=0;i<std::size(words);++i)
        if (ps2::ld16(sprite+2*i)!=words[i]) return false;
    return true;
}

inline bool same_texture(const ps2::Cpu &cpu,const ps2::screen_source::Draw &draw,const Caption &row) {
    const auto &texture=draw.texture;
    const auto psm=unsigned(texture.tex0>>20)&63u;
    const ps2::scene_source::ImageSource image{0xadeae0u+row.texture*320u,0,0};
    return cpu.r[18].w[0]==row.texture && texture.image==image &&
        ps2::gs::is_four(psm) && ((texture.tex0>>26)&255u)==0x88u &&
        draw.vertices[0].u==row.x*16+8 && draw.vertices[0].v==row.y*16+8 &&
        draw.vertices[1].u==(row.x+row.width)*16+8 && draw.vertices[1].v==(row.y+row.height)*16+8;
}

// The original list writes the selected descriptor before drawing the name and
// uses the source width to place its A/B/C/D letter. Keep that relationship in the
// native draw queue, using the current list values so no continuation is retained.
template<class Prepare>
bool draw(ps2::Cpu &cpu,unsigned widget,unsigned index,unsigned sprite,unsigned sp,
          ps2::screen_source::Draw &draw,Prepare prepare) {
    const auto caller=ps2::ld64(sp+2368);
    if ((caller!=0x304964u && caller!=0x32b504u) || ps2::ld64(sp+2312)!=0x1163f4u ||
        ps2::ld64(sp+2352)!=0x11907cu || ps2::ld32(widget+12)!=0 ||
        ps2::ld32(name_widget)!=sprites || ps2::ld32(letter_widget)!=letter_sprites ||
        ps2::ld32(0x56e288)!=0x3f800000u || ps2::ld32(0x56e28c)!=0x3f800000u) return false;

    const unsigned name_index=ps2::ld16(name_widget+8);
    const auto *name=caption(name_index);
    if (!name || !same_sprite(sprites+20*name_index,*name)) return false;
    const auto name_x=std::int16_t(ps2::ld16(name_widget+4));
    const auto letter_x=std::int16_t(ps2::ld16(letter_widget+4));
    const auto letter_index=std::int16_t(ps2::ld16(letter_widget+8));
    if (letter_index>=0 && (letter_index>=4 || letter_x!=name_x+int(name->width))) return false;

    const bool letter=widget==letter_widget;
    const Caption suffix{807,0,180+18*index,18,18,{}};
    const auto &source=letter ? suffix : *name;
    if (letter ? (index>=4 || sprite!=letter_sprites+20*index || !same_sprite(sprite,suffix)) :
                 (index!=name_index || sprite!=sprites+20*name_index)) return false;
    if (!same_texture(cpu,draw,source) || cpu.r[22].d[0]>65535 || cpu.r[30].d[0]>65535) return false;
    const auto x=cpu.r[22].sd[0]+std::int16_t(ps2::ld16(widget+4))*16;
    const auto y=cpu.r[30].sd[0]+std::int16_t(ps2::ld16(widget+6))*16;
    const auto &a=draw.vertices[0];
    const auto &z=draw.vertices[1];
    if (x%16 || y%16 || x<0 || y<0 || x!=a.x || y!=a.y || z.x>65535 || z.y>65535 ||
        x+source.width*16!=z.x || y+source.height*16!=z.y || (a.rgba>>24)>128) return false;
    const auto *prepared=prepare(name_index,*name);
    if (!prepared) return false;

    const auto shift=(prepared->width-name->width)*16;
    if (z.x+shift>65535) return false;
    if (letter) {
        draw.vertices[0].x+=shift;
        draw.vertices[1].x+=shift;
        return true;
    }
    if (!(a.rgba>>24)) {
        draw.material_only=true;
        return true;
    }
    // Let the same source scissor clip the name and its suffix in the wide
    // target. The original signed actor position can cross either source edge.
    const auto &image=prepared->image;
    const auto u=prepared->width*image.raster_scale()*16, v=name->height*image.raster_scale()*16;
    if(!ps2::at1_caption_image::paint(cpu,image,{image_owner|name_index,0,0},{0,0,u,v},draw))
        return false;
    draw.paint->bounds=std::array<unsigned,4>{a.x,a.y,z.x+shift,z.y};
    return true;
}

} // namespace at1::enemy_name_captions
