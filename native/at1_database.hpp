#pragma once

#include "at1_source_ram_view.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace at1::database {

// SLPS-256.04. A view borrows either live EE RAM or the authenticated cold
// image. String fields are guest pointers in BOTH, never host pointers.
// Keep the observer on each field read: looking up a row must not fetch a
// later guest write to a different field, or retain a stale copy of the row.
struct View {
    source_ui::SourceRamView memory;
    std::uint32_t bias{}; // guest address of byte zero; zero for live RAM
};
struct Row {
    View view;
    std::uint32_t address;
protected:
    std::uint32_t u32(unsigned field) const { return view.memory.u32(address-view.bias+field); }
    unsigned u16(unsigned field) const { return view.memory.u16(address-view.bias+field); }
    int s16(unsigned field) const { return view.memory.s16(address-view.bias+field); }
};

template<class Record> struct Table {
    std::uint32_t base;
    unsigned count, first_id=0;
    static constexpr unsigned stride=sizeof(typename Record::Layout);
    constexpr unsigned end_id() const { return first_id+count; }
    constexpr bool contains(unsigned id) const { return id>=first_id && id<end_id(); }
    std::optional<Record> row(View view,unsigned index) const {
        if(index>=count)return {};
        const auto address=base+index*stride;
        if(address<view.bias || !view.memory.range(address-view.bias,stride))return {};
        return Record{{view,address}};
    }
    std::optional<Record> find(View view,unsigned id) const {
        return contains(id)?row(view,id-first_id):std::nullopt;
    }
};

// Layouts document the stored records, not C++ objects overlaid on guest RAM.
// Unknown fields stay opaque; only proven consumers give a field its meaning.
struct Skill : Row {
    struct Layout {
        std::uint32_t name,alternate_name;
        std::int16_t level;
        std::byte unknown[10];
        std::uint32_t description;
    };
    auto name() const { return u32(offsetof(Layout,name)); }
    auto alternate_name() const { return u32(offsetof(Layout,alternate_name)); }
    auto level() const { return s16(offsetof(Layout,level)); }
    auto description() const { return u32(offsetof(Layout,description)); }
};
struct Enemy : Row {
    struct Layout {
        std::uint32_t name;
        std::byte unknown[38];
        std::uint16_t bank;
        std::byte tail[20];
    };
    auto name() const { return u32(offsetof(Layout,name)); }
    auto bank() const { return u16(offsetof(Layout,bank)); }
};
struct Song : Row {
    struct Layout {
        std::byte unknown[132];
        std::uint32_t description,other_text,bonus;
    };
    auto description() const { return u32(offsetof(Layout,description)); }
};
struct Crystal : Row {
    struct Layout {
        std::uint32_t name;
        std::byte unknown[2];
        std::uint16_t rank,effect,magnitude,slot;
        std::byte body[50];
        std::uint32_t description;
    };
    auto name() const { return u32(offsetof(Layout,name)); }
    auto rank() const { return u16(offsetof(Layout,rank)); }
    auto slot() const { return u16(offsetof(Layout,slot)); }
    auto description() const { return u32(offsetof(Layout,description)); }
};
struct UsableItem : Row {
    struct Layout {
        std::uint32_t name,alternate_name;
        std::byte unknown[22];
        std::uint16_t effect;
        std::byte body[14];
        std::uint16_t category,subtype;
        std::byte tail[10];
        std::uint32_t description;
    };
    auto name() const { return u32(offsetof(Layout,name)); }
    auto effect() const { return u16(offsetof(Layout,effect)); }
    auto category() const { return u16(offsetof(Layout,category)); }
    auto subtype() const { return u16(offsetof(Layout,subtype)); }
    auto description() const { return u32(offsetof(Layout,description)); }
};
// 18895c searches by product, not by ordinal or by recipe-card ID. The
// following -1 terminator is part of the image, never a craftable product.
struct Recipe : Row {
    struct Layout {
        std::int16_t product,ingredients[4];
        std::byte reserved[2];
        std::uint32_t variant_names[3];
    };
    auto product() const { return s16(offsetof(Layout,product)); }
    std::optional<int> ingredient(unsigned slot) const {
        if(slot>=4)return {};
        return s16(offsetof(Layout,ingredients)+2*slot);
    }
    std::optional<std::uint32_t> variant_name(unsigned variant) const {
        if(variant<1 || variant>3)return {};
        return u32(offsetof(Layout,variant_names)+4*(variant-1));
    }
};
struct RecipeSpeaker : Row {
    struct Layout { std::uint32_t missing,other[6],made,last; };
    auto missing() const { return u32(offsetof(Layout,missing)); }
    auto made() const { return u32(offsetof(Layout,made)); }
};
struct TextPointer : Row {
    using Layout=std::uint32_t;
    auto text() const { return u32(0); }
};

// 2d7768/2d9204 resolve the family and local ordinal. The name selector
// 2d77cc uses field zero for ordinary items, but NOT for the four card banks.
template<unsigned Size,unsigned NameOffset=0> struct NamedItem : Row {
    using Layout=std::byte[Size];
    static_assert(NameOffset+4<=Size);
    auto name() const { return u32(NameOffset); }
};
inline constexpr Table<NamedItem<112>> accessories{0x711d90,20,0};
inline constexpr Table<NamedItem<108>> armor{0x711150,29,20};
inline constexpr Table<NamedItem<20>> key_items{0x712eb0,12,49};
inline constexpr Table<NamedItem<32>> materials{0x712a70,34,61};
inline constexpr Table<NamedItem<44>> compound_items{0x712650,24,95};
inline constexpr Table<UsableItem> usable_items{0x70f088,72,119};
inline constexpr Table<NamedItem<108>> weapons{0x710288,35,191};
inline constexpr Table<Crystal> crystals{0x7056c8,340,226};
inline constexpr Table<NamedItem<16,12>> recipe_cards{0x6eab18,108,566};
inline constexpr Table<NamedItem<24,16>> monster_cards{0x6eb1d8,124,674};
inline constexpr Table<NamedItem<52,48>> character_cards{0x6ebd78,28,798};
inline constexpr Table<NamedItem<16,12>> secret_cards{0x6ec328,99,826};
inline constexpr unsigned money_id=secret_cards.end_id();

inline constexpr Table<Skill> skills{0x6e64a0,309};
inline constexpr Table<Enemy> enemies{0x6f2620,171};
inline constexpr Table<Song> songs{0x70b118,105};
inline constexpr Table<Recipe> recipes{0x712fa0,108};
inline constexpr Table<RecipeSpeaker> recipe_speakers{0x8bbfa8,4};
inline constexpr Table<TextPointer> recipe_grades{0x8bc038,4},enemy_suffixes{0x8bc0b0,5},actor_names{0x6f2028,8};
static_assert(skills.stride==24 && enemies.stride==64 && songs.stride==144 &&
              usable_items.stride==64 && crystals.stride==68 && recipes.stride==24 && recipe_speakers.stride==36);

// 188a74 returns the selected variant through lw v0,8(t7). For this path
// t7 survives up to the rename formatter. Base and alternate item names
// come from different banks and do not have a recipe-field witness.
struct RecipeVariant {
    Recipe recipe;
    unsigned number;
};
inline std::optional<RecipeVariant> recipe_variant_at(View view,std::uint32_t field) {
    const auto offset=field-recipes.base;
    const auto row=recipes.row(view,offset/recipes.stride);
    constexpr unsigned first=offsetof(Recipe::Layout,variant_names);
    const auto column=offset%recipes.stride;
    if(!row || column<first || column%4)return {};
    return RecipeVariant{*row,1+(column-first)/4};
}

// Five physical skill families, nine slots each. Do not admit titles, empty
// slots or descriptions belonging to other kinds of skills into this role.
inline constexpr unsigned physical_slots=5*9;
using SkillDescriptions=std::array<std::uint32_t,physical_slots>;
inline SkillDescriptions physical_descriptions(View view) {
    SkillDescriptions result{};
    for(unsigned i=0;i<physical_slots;++i) {
        const auto row=skills.find(view,skills.end_id()-physical_slots+i);
        if(!row)continue;
        const auto text=row->description();
        if(text>=view.bias && view.memory.range(text-view.bias,1) && view.memory[text-view.bias])result[i]=text;
    }
    std::ranges::sort(result);
    return result;
}

inline bool usable_family_matches(View view) {
    constexpr unsigned family=5;
    const auto bounds=0x896e40-view.bias+2*family;
    return view.memory.eq16(bounds,usable_items.first_id) && view.memory.eq16(bounds+2,usable_items.end_id()) &&
           view.memory.eq16(0x896e60-view.bias+2*family,family);
}
} // namespace at1::database
