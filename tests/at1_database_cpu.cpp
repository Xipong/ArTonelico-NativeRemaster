#include "at1_database.hpp"
#include <cassert>
#include <iostream>
#include <vector>

namespace db=at1::database;
static unsigned observations,observed_at;
static std::size_t observed_size;
static void observe(std::uint32_t at,std::size_t size) {
    ++observations;observed_at=at;observed_size=size;
}

int main() {
    std::vector<std::uint8_t> ram(0x900000);
    const db::View live{{ram.data(),ram.size(),observe}};
    auto store=[&](unsigned at,unsigned value,unsigned size=4) {
        for(unsigned i=0;i<size;++i)ram.at(at+i)=std::uint8_t(value>>(8*i));
    };
    const auto skill=db::skills.find(live,266);
    assert(skill && observations==0 && !db::skills.find(live,309));
    constexpr unsigned at=0x6e64a0+266*24;
    store(at+8,0xfffe,2);
    assert(skill->level()==-2 && observations==1 && observed_at==at+8 && observed_size==2);
    store(at+20,0x800000);store(0x800000,0x1234);
    assert(skill->description()==0x800000 && observed_at==at+20 && observed_size==4);
    store(at+20,0x800010);store(0x800010,0x5678);
    assert(skill->description()==0x800010); // same handle, fresh RAM
    store(at+4,0x800000);
    const auto roster=db::physical_descriptions(live);
    assert(roster.back()==0x800010 && std::ranges::count(roster,0u)==44);
    const auto before=observations;
    const db::View cold{std::span(ram).subspan(0xff000),0xff000};
    assert(db::physical_descriptions(cold)==roster && observations==before);
    assert(!db::skills.find({std::span(ram).first(at+23)},266));

    const auto item=db::usable_items.find(live,119);
    assert(item && !db::usable_items.find(live,118) && !db::usable_items.find(live,191));
    store(0x70f088+30,76,2);store(0x70f088+46,1,2);store(0x70f088+48,3,2);
    assert(item->effect()==76 && item->category()==1 && item->subtype()==3);
    store(0x896e4a,119,2);store(0x896e4c,191,2);store(0x896e6a,5,2);
    assert(db::usable_family_matches(live));
    store(0x896e4c,192,2);assert(!db::usable_family_matches(live));
    const auto recipe=db::recipes.find(live,2);
    store(0x712fa0+48,99,2);store(0x712fa0+52,226,2);store(0x712fa0+54,0xffff,2);
    store(0x712fa0+64,0x818181);
    assert(recipe && recipe->product()==99 && recipe->ingredient(1)==226 && recipe->ingredient(2)==-1);
    assert(!recipe->ingredient(4) && !recipe->variant_name(0) && !recipe->variant_name(4));
    assert(recipe->variant_name(2)==0x818181 && !db::recipes.find(live,108));
    const auto selected=db::recipe_variant_at(live,0x712fa0+64);
    assert(selected && selected->number==2 && selected->recipe.product()==99);
    assert(!db::recipe_variant_at(live,0x712fa0+54) && !db::recipe_variant_at(live,0x712fa0+63));
    assert(!db::recipe_variant_at(live,0x70f088) && !db::recipe_variant_at(live,0x712fa0+108*24+12));
    store(0x7056c8+339*68+64,0x828282);
    assert(db::crystals.find(cold,565)->description()==0x828282 && !db::crystals.find(cold,566));
    store(0x6f2620+170*64,0x838383);
    assert(db::enemies.find(live,170)->name()==0x838383 && !db::enemies.find(live,171));

    // Python checks these extents against the actual installed bank directory.
    auto emit=[](const char *bank,auto table,unsigned terminators=0) {
        std::cout<<bank<<' '<<table.base-0xff000<<' '<<(table.count+terminators)*table.stride<<'\n';
    };
    emit("skills",db::skills);emit("enemies",db::enemies);emit("songs",db::songs);
    emit("recipes",db::recipes,1);emit("crystals",db::crystals);
    unsigned next_id=0;
    auto family=[&](const char *bank,auto table,unsigned name_offset) {
        assert(table.first_id==next_id);
        for(unsigned id=table.first_id;id<table.end_id();++id) {
            store(table.base+(id-table.first_id)*table.stride+name_offset,id+1);
            assert(table.find(live,id)->name()==id+1);
        }
        next_id=table.end_id();
        if(bank)emit(bank,table);
    };
    family("items",db::accessories,0);family("items",db::armor,0);family("items",db::key_items,0);
    family("items",db::materials,0);family("items",db::compound_items,0);family("items",db::usable_items,0);
    family("items",db::weapons,0);family(nullptr,db::crystals,0);family("cards",db::recipe_cards,12);
    family("cards",db::monster_cards,16);family("cards",db::character_cards,48);family("cards",db::secret_cards,12);
    assert(next_id==925 && db::money_id==925);
}
