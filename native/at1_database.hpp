#pragma once

#include "at1_source_ram_view.hpp"
#include "at1_retail_elf.hpp"
#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::database {

using Bytes=std::span<const std::uint8_t>;
enum class Part {
    skills,enemies,crystals,songs,usable_items,weapons,armor,accessories,compound_items,materials,key_items,
    family_bounds,family_types,family_names,recipe_cards,monster_cards,character_cards,secret_cards,recipes,
    recipe_speakers,recipe_grades,enemy_suffixes,actor_names,count
};
// Text identity includes the pool: equal spellings at distinct offsets must
// not collapse, while multiple references to the same slot must still alias.
struct TextId {
    unsigned pool=~0u,offset{};
    auto operator<=>(const TextId &) const = default;
};
inline Bytes slice(Bytes bytes,unsigned offset,unsigned size) {
    if(offset>bytes.size() || size>bytes.size()-offset)return {};
    return bytes.subspan(offset,size);
}
struct Row {
    Bytes bytes;
    using Text=TextId;
    using Decode=TextId (*)(std::uint32_t);
    Decode decode;
    unsigned u16(unsigned field) const { return bytes[field] | unsigned(bytes[field+1])<<8; }
    int s16(unsigned field) const { return std::int16_t(u16(field)); }
    TextId ref(unsigned field) const { return decode(u16(field) | (u16(field+2)<<16)); }
};

// Borrow independent blocks, including offset zero. No row or string can
// spill into the next block. Native references are one-based pool offsets;
// the retail reader supplies its own decoder for the original wire format.
template<std::size_t Pools=1> struct View {
    using Fields=Row;
    std::array<Bytes,unsigned(Part::count)> tables{};
    std::array<Bytes,Pools> strings{};
    Row::Decode decode=[](std::uint32_t id){return id?TextId{0,id-1}:TextId{};};
    std::optional<Row> record(Part part,unsigned offset,unsigned size) const {
        const auto bytes=slice(tables[unsigned(part)],offset,size);
        if(bytes.empty())return {};
        return Row{bytes,decode};
    }
    Bytes text(TextId id) const {
        if(id.pool>=strings.size() || id.offset>=strings[id.pool].size())return {};
        const auto tail=strings[id.pool].subspan(id.offset);
        const auto end=std::ranges::find(tail,0);
        return end==tail.end()?Bytes{}:tail.first(end-tail.begin()+1);
    }
    bool nonempty(TextId id) const { return text(id).size()>1; }
};

template<template<class,unsigned...> class Record,unsigned... Args> struct Table {
    Part part;
    unsigned count, first_id=0;
    static constexpr unsigned stride=sizeof(typename Record<Row,Args...>::Layout);
    constexpr unsigned end_id() const { return first_id+count; }
    constexpr bool contains(unsigned id) const { return id>=first_id && id<end_id(); }
    template<class Source> std::optional<Record<typename Source::Fields,Args...>>
    row(const Source &view,unsigned index) const {
        if(index>=count)return {};
        const auto fields=view.record(part,index*stride,stride);
        if(!fields)return {};
        return Record<typename Source::Fields,Args...>{*fields};
    }
    auto find(const auto &view,unsigned id) const {
        return contains(id)?row(view,id-first_id):std::nullopt;
    }
};

// Layouts document the stored records, not C++ objects overlaid on guest RAM.
// Unknown fields stay opaque; only proven consumers give a field its meaning.
template<class Fields> struct Skill {
    Fields fields;
    struct Layout {
        std::uint32_t name,alternate_name;
        std::int16_t level;
        std::byte unknown[10];
        std::uint32_t description;
    };
    auto name() const { return fields.ref(offsetof(Layout,name)); }
    auto alternate_name() const { return fields.ref(offsetof(Layout,alternate_name)); }
    auto level() const { return fields.s16(offsetof(Layout,level)); }
    auto description() const { return fields.ref(offsetof(Layout,description)); }
};
template<class Fields> struct Enemy {
    Fields fields;
    struct Layout {
        std::uint32_t name;
        std::byte unknown[38];
        std::uint16_t bank;
        std::byte tail[20];
    };
    auto name() const { return fields.ref(offsetof(Layout,name)); }
    auto bank() const { return fields.u16(offsetof(Layout,bank)); }
};
template<class Fields> struct Song {
    Fields fields;
    struct Layout {
        std::byte unknown[132];
        std::uint32_t description,other_text,bonus;
    };
    auto description() const { return fields.ref(offsetof(Layout,description)); }
};
template<class Fields> struct Crystal {
    Fields fields;
    struct Layout {
        std::uint32_t name;
        std::byte unknown[2];
        std::uint16_t rank,effect,magnitude,slot;
        std::byte body[50];
        std::uint32_t description;
    };
    auto name() const { return fields.ref(offsetof(Layout,name)); }
    auto rank() const { return fields.u16(offsetof(Layout,rank)); }
    auto slot() const { return fields.u16(offsetof(Layout,slot)); }
    auto description() const { return fields.ref(offsetof(Layout,description)); }
};
template<class Fields> struct UsableItem {
    Fields fields;
    struct Layout {
        std::uint32_t name,alternate_name;
        std::byte unknown[22];
        std::uint16_t effect;
        std::byte body[14];
        std::uint16_t category,subtype;
        std::byte tail[10];
        std::uint32_t description;
    };
    auto name() const { return fields.ref(offsetof(Layout,name)); }
    auto effect() const { return fields.u16(offsetof(Layout,effect)); }
    auto category() const { return fields.u16(offsetof(Layout,category)); }
    auto subtype() const { return fields.u16(offsetof(Layout,subtype)); }
    auto description() const { return fields.ref(offsetof(Layout,description)); }
};
// 18895c searches by product, not by ordinal or by recipe-card ID. The
// following -1 terminator is part of the image, never a craftable product.
template<class Fields> struct Recipe {
    Fields fields;
    struct Layout {
        std::int16_t product,ingredients[4];
        std::byte reserved[2];
        std::uint32_t variant_names[3];
    };
    auto product() const { return fields.s16(offsetof(Layout,product)); }
    std::optional<int> ingredient(unsigned slot) const {
        if(slot>=4)return {};
        return fields.s16(offsetof(Layout,ingredients)+2*slot);
    }
    std::optional<typename Fields::Text> variant_name(unsigned variant) const {
        if(variant<1 || variant>3)return {};
        return fields.ref(offsetof(Layout,variant_names)+4*(variant-1));
    }
};
template<class Fields> struct RecipeSpeaker {
    Fields fields;
    struct Layout { std::uint32_t missing,other[6],made,last; };
    auto missing() const { return fields.ref(offsetof(Layout,missing)); }
    auto made() const { return fields.ref(offsetof(Layout,made)); }
};
template<class Fields> struct TextPointer {
    Fields fields;
    using Layout=std::uint32_t;
    auto text() const { return fields.ref(0); }
};
template<class Fields> struct FamilyValue {
    Fields fields;
    using Layout=std::uint16_t;
    auto value() const { return fields.u16(0); }
};

// 2d7768/2d9204 resolve the family and local ordinal. The name selector
// 2d77cc uses field zero for ordinary items, but NOT for the four card banks.
template<class Fields,unsigned Size,unsigned NameOffset=0> struct NamedItem {
    Fields fields;
    using Layout=std::byte[Size];
    static_assert(NameOffset+4<=Size);
    auto name() const { return fields.ref(NameOffset); }
};
inline constexpr Table<NamedItem,112> accessories{Part::accessories,20,0};
inline constexpr Table<NamedItem,108> armor{Part::armor,29,20};
inline constexpr Table<NamedItem,20> key_items{Part::key_items,12,49};
inline constexpr Table<NamedItem,32> materials{Part::materials,34,61};
inline constexpr Table<NamedItem,44> compound_items{Part::compound_items,24,95};
inline constexpr Table<UsableItem> usable_items{Part::usable_items,72,119};
inline constexpr Table<NamedItem,108> weapons{Part::weapons,35,191};
inline constexpr Table<Crystal> crystals{Part::crystals,340,226};
inline constexpr Table<NamedItem,16,12> recipe_cards{Part::recipe_cards,108,566};
inline constexpr Table<NamedItem,24,16> monster_cards{Part::monster_cards,124,674};
inline constexpr Table<NamedItem,52,48> character_cards{Part::character_cards,28,798};
inline constexpr Table<NamedItem,16,12> secret_cards{Part::secret_cards,99,826};
inline constexpr unsigned money_id=secret_cards.end_id();

inline constexpr Table<Skill> skills{Part::skills,309};
inline constexpr Table<Enemy> enemies{Part::enemies,171};
inline constexpr Table<Song> songs{Part::songs,105};
inline constexpr Table<Recipe> recipes{Part::recipes,108};
inline constexpr Table<RecipeSpeaker> recipe_speakers{Part::recipe_speakers,4};
inline constexpr Table<TextPointer> recipe_grades{Part::recipe_grades,4},enemy_suffixes{Part::enemy_suffixes,5},actor_names{Part::actor_names,8};
inline constexpr Table<FamilyValue> family_bounds{Part::family_bounds,13},family_types{Part::family_types,12};
inline constexpr Table<TextPointer> family_names{Part::family_names,12};
static_assert(skills.stride==24 && enemies.stride==64 && songs.stride==144 &&
              usable_items.stride==64 && crystals.stride==68 && recipes.stride==24 && recipe_speakers.stride==36);

// Five physical skill families, nine slots each. Do not admit titles, empty
// slots or descriptions belonging to other kinds of skills into this role.
inline constexpr unsigned physical_slots=5*9;
template<class Source> auto physical_descriptions(const Source &view) {
    std::array<typename Source::Fields::Text,physical_slots> result{};
    for(unsigned i=0;i<physical_slots;++i) {
        const auto row=skills.find(view,skills.end_id()-physical_slots+i);
        if(!row)continue;
        const auto text=row->description();
        if(view.nonempty(text))result[i]=text;
    }
    std::ranges::sort(result);
    return result;
}
template<class Id> bool is_physical_description(const std::array<Id,physical_slots> &roster,Id text) {
    return text!=Id{} && std::ranges::binary_search(roster,text);
}

inline bool usable_family_matches(const auto &view) {
    constexpr unsigned family=5;
    const auto first=family_bounds.find(view,family),end=family_bounds.find(view,family+1),type=family_types.find(view,family);
    return first && first->value()==usable_items.first_id && end && end->value()==usable_items.end_id() &&
           type && type->value()==family;
}

// SLPS-256.04 adapter. The file coordinates below are also the order of the
// concatenated extents in each installed component (tools/program_image.py).
// Four small UI lookups remain in the complement, not in the .at1db files.
namespace retail {
inline constexpr auto relocation=ps2::RetailElf::guest_base-ps2::RetailElf::file_offset;
struct Banks {
    Bytes skills,enemies,crystals,songs,items,cards,recipes,strings;
    Bytes recipe_speakers,recipe_grades,enemy_suffixes,actor_names;
    Bytes enemy_suffix_strings{};
};
struct Extent {
    Part part;
    Bytes Banks::*bank;
    unsigned start,size;
    constexpr Extent(auto table,Bytes Banks::*member,unsigned offset,unsigned terminators=0):
        part(table.part),bank(member),start(offset),size((table.count+terminators)*table.stride){}
};
inline constexpr Extent extents[]={
    {skills,&Banks::skills,0x5e74a0},{enemies,&Banks::enemies,0x5f3620},
    {crystals,&Banks::crystals,0x6066c8},{songs,&Banks::songs,0x60c118},
    {usable_items,&Banks::items,0x610088},{weapons,&Banks::items,0x611288},
    {armor,&Banks::items,0x612150},{accessories,&Banks::items,0x612d90},
    {compound_items,&Banks::items,0x613650},{materials,&Banks::items,0x613a70},
    {key_items,&Banks::items,0x613eb0},{family_bounds,&Banks::items,0x797e40},
    {family_types,&Banks::items,0x797e60},{family_names,&Banks::items,0x797e78},
    {recipe_cards,&Banks::cards,0x5ebb18},{monster_cards,&Banks::cards,0x5ec1d8},
    {character_cards,&Banks::cards,0x5ecd78},{secret_cards,&Banks::cards,0x5ed328},
    {recipes,&Banks::recipes,0x613fa0,1},{recipe_speakers,&Banks::recipe_speakers,0x7bcfa8},
    {recipe_grades,&Banks::recipe_grades,0x7bd038},{enemy_suffixes,&Banks::enemy_suffixes,0x7bd0b0},
    {actor_names,&Banks::actor_names,0x5f3028}
};
static_assert([]{
    for(unsigned i=0;i<std::size(extents);++i)if(unsigned(extents[i].part)!=i)return false;
    return std::size(extents)==unsigned(Part::count);
}());
struct Pool { unsigned start,end; Bytes Banks::*bank=&Banks::strings; };
// The reward formatter's empty suffix and fullwidth A–D live in the
// complement, not in ui.at1strings. Do not span the gap between the two.
inline constexpr Pool enemy_suffix_pool{0x97ab60,0x97ab88,&Banks::enemy_suffix_strings};
inline constexpr Pool pools[]={
    {0x84e298,0x84e7c0},{0x8a1e00,0x8b2528},{0x8b2ca0,0x8b2d38},{0x8b3220,0x8b3240},
    {0x8b41f8,0x8bd6a8},{0x8bee70,0x8c6e80},{0x8c7f30,0x8c9588},{0x8d44e8,0x902e00},
    {0x90c260,0x90c350},{0x9115d8,0x911620},{0x911ac0,0x912730},{0x912c18,0x91d010},
    {0x924498,0x9244d0},{0x92a3e0,0x93a8c0},{0x93bcf8,0x93cdc0},{0x93d380,0x93dad8},
    {0x93ed68,0x940650},{0x941860,0x960f48},{0x9616b8,0x9622f0},{0x979448,0x9796d0},
    {0x979dd8,0x979de0},{0x97a428,0x97ab30},enemy_suffix_pool
};
inline TextId text_id(std::uint32_t source) {
    const auto offset=source-relocation;
    for(unsigned i=0;i<std::size(pools);++i)
        if(offset>=pools[i].start && offset<pools[i].end)return {i,offset-pools[i].start};
    return {};
}
inline std::uint32_t source(TextId id) {
    if(id.pool>=std::size(pools))return 0;
    const auto pool=pools[id.pool];
    return id.offset<pool.end-pool.start?relocation+pool.start+id.offset:0;
}
using Cold=View<std::size(pools)>;
inline Cold from_banks(const Banks &banks) {
    Cold view;
    view.decode=text_id;
    unsigned cursor=0;
    Bytes Banks::*previous=nullptr;
    for(const auto &extent:extents) {
        if(previous!=extent.bank)cursor=0;
        view.tables[unsigned(extent.part)]=slice(banks.*extent.bank,cursor,extent.size);
        cursor+=extent.size;
        previous=extent.bank;
    }
    previous=nullptr;
    for(unsigned i=0;i<std::size(pools);++i) {
        const auto &pool=pools[i];
        if(previous!=pool.bank)cursor=0;
        const auto size=pool.end-pool.start;
        view.strings[i]=slice(banks.*pool.bank,cursor,size);
        cursor+=size;
        previous=pool.bank;
    }
    return view;
}
// Compatibility input from the authenticated loader. Borrow just the same
// bounded pieces as from_banks; no image or address bias escapes the adapter.
inline Cold from_image(Bytes image) {
    Cold view;
    view.decode=text_id;
    for(const auto &extent:extents)view.tables[unsigned(extent.part)]=slice(image,extent.start,extent.size);
    for(unsigned i=0;i<std::size(pools);++i)
        view.strings[i]=slice(image,pools[i].start,pools[i].end-pools[i].start);
    return view;
}

// Live operands can point outside the installed pools. Keep those pointers
// intact for the guest call witnesses. Looking up a row observes no bytes;
// every field observes exactly its own range, even on a reused handle.
struct Live {
    source_ui::SourceRamView memory;
    struct Fields {
        using Text=std::uint32_t;
        source_ui::SourceRamView memory;
        unsigned address;
        unsigned u16(unsigned field) const { return memory.u16(address+field); }
        int s16(unsigned field) const { return memory.s16(address+field); }
        Text ref(unsigned field) const { return memory.u32(address+field); }
        bool matches(std::uint32_t pointer) const { return pointer==address; }
        bool unchanged(const Row &row) const {
            return std::ranges::equal(memory.read(address,unsigned(row.bytes.size())),row.bytes);
        }
    };
    std::optional<Fields> record(Part part,unsigned offset,unsigned size) const {
        const auto address=relocation+extents[unsigned(part)].start+offset;
        if(!memory.range(address,size))return {};
        return Fields{memory,address};
    }
    bool nonempty(std::uint32_t text) const { return memory.range(text,1) && memory[text]; }
};

// 188a74 returns the selected variant through lw v0,8(t7). For this path
// t7 survives up to the rename formatter. Base and alternate item names
// come from different banks and do not have a recipe-field witness.
struct RecipeVariant {
    Recipe<Live::Fields> recipe;
    unsigned number;
};
inline std::optional<RecipeVariant> recipe_variant_at(const Live &view,std::uint32_t field) {
    const auto offset=field-relocation-extents[unsigned(recipes.part)].start;
    const auto row=recipes.row(view,offset/recipes.stride);
    constexpr unsigned first=offsetof(Recipe<Live::Fields>::Layout,variant_names);
    const auto column=offset%recipes.stride;
    if(!row || column<first || column%4)return {};
    return RecipeVariant{*row,1+(column-first)/4};
}
} // namespace retail
} // namespace at1::database
