#include "at1_database.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <set>
#include <vector>

namespace db=at1::database;
namespace retail=db::retail;
using Buffer=std::vector<std::uint8_t>;
static unsigned observations,observed_at;
static std::size_t observed_size;
static void observe(std::uint32_t at,std::size_t size) {
    ++observations;observed_at=at;observed_size=size;
}

// No guest, program or encoded retail pointers. Even byte zero of each
// unrelated allocation is a valid record or string.
static void independent_tables() {
    Buffer skills(267*24),items(64),recipes(24),cards(16),crystals(68),strings{'A',0,'B',0,0,'X'};
    skills[266*24+20]=1;
    skills[265*24+20]=5; // blank
    skills[264*24+20]=6; // no NUL within this pool
    skills[263*24+20]=3; // wrong skill family
    items[0]=3;items[30]=76;items[46]=1;items[48]=3;
    recipes[0]=119;recipes[2]=226;recipes[4]=recipes[5]=255;recipes[16]=3;
    cards[12]=1;crystals[12]=2;crystals[64]=1;
    db::View<> cold;
    cold.tables[unsigned(db::skills.part)]=skills;
    cold.tables[unsigned(db::usable_items.part)]=items;
    cold.tables[unsigned(db::recipes.part)]=recipes;
    cold.tables[unsigned(db::recipe_cards.part)]=cards;
    cold.tables[unsigned(db::crystals.part)]=crystals;
    cold.strings[0]=strings;
    const auto roster=db::physical_descriptions(cold);
    const auto item=db::usable_items.find(cold,119);
    const auto recipe=db::recipes.find(cold,0);
    const auto crystal=db::crystals.find(cold,226);
    assert((roster.front()==db::TextId{0,0}) && std::ranges::count(roster,db::TextId{})==44);
    assert(cold.text(roster.front()).data()==strings.data() && cold.text(roster.front()).size()==2);
    assert(item && item->effect()==76 && item->category()==1 && item->subtype()==3);
    assert(recipe && recipe->product()==119 && recipe->ingredient(0)==226 && recipe->ingredient(1)==-1);
    assert(recipe->variant_name(2)==item->name() && cold.text(item->name()).front()=='B');
    assert(crystal && crystal->slot()==2 && crystal->description()==roster.front());
    assert(db::recipe_cards.find(cold,566)->name()==roster.front());
    assert(!db::usable_family_matches(cold) && !db::usable_items.find(cold,120) && !db::skills.find(cold,267));
    cold.tables[unsigned(db::crystals.part)]=std::span(crystals).first(67);
    assert(!db::crystals.find(cold,226) && !db::enemies.find(cold,0) && !observations);
}

static void installed_banks(char **paths) {
    auto read=[](const char *path) {
        std::ifstream input(path,std::ios::binary);
        assert(input);
        return Buffer(std::istreambuf_iterator<char>(input),{});
    };
    const auto skills=read(paths[0]),enemies=read(paths[1]),crystals=read(paths[2]),songs=read(paths[3]),
        items=read(paths[4]),cards=read(paths[5]),recipes=read(paths[6]),strings=read(paths[7]),speakers=read(paths[8]);
    const auto suffixes=read(paths[9]),letters=read(paths[10]);
    const auto cold=retail::from_banks({skills,enemies,crystals,songs,items,cards,recipes,strings,speakers,{},suffixes,{},letters});
    for(unsigned i=0;i<5;++i) {
        const auto id=db::enemy_suffixes.find(cold,i)->text();
        assert(retail::source(id)==0xa79b60+8*i);
        const auto text=cold.text(id);
        assert(text.size()==(i?3:1) && text.data()==letters.data()+8*i);
        if(i)assert(text[0]==0x82 && text[1]==0x5f+i);
    }
    assert(db::usable_family_matches(cold));
    assert(db::recipes.find(cold,2)->product()==99 && !db::recipes.find(cold,108));
    assert(db::weapons.find(cold,191)->fields.bytes.data()==items.data()+72*64);
    assert(db::monster_cards.find(cold,674)->fields.bytes.data()==cards.data()+108*16);
    assert(db::enemies.find(cold,170) && db::songs.find(cold,104));
    for(unsigned i=0;i<108;++i) {
        const auto recipe=db::recipes.find(cold,i).value();
        for(unsigned n=1;n<=3;++n)assert(!cold.text(recipe.variant_name(n).value()).empty());
    }
    auto check_names=[&](auto table) {
        for(unsigned id=table.first_id;id<table.end_id();++id)
            assert(!cold.text(table.find(cold,id)->name()).empty());
    };
    check_names(db::accessories);check_names(db::armor);check_names(db::key_items);
    check_names(db::materials);check_names(db::compound_items);check_names(db::usable_items);
    check_names(db::weapons);check_names(db::recipe_cards);check_names(db::monster_cards);
    check_names(db::character_cards);check_names(db::secret_cards);check_names(db::enemies);check_names(db::skills);
    for(unsigned id=0;id<db::skills.count;++id) {
        const auto skill=db::skills.find(cold,id).value();
        assert(!cold.text(skill.alternate_name()).empty() && !cold.text(skill.description()).empty());
    }
    for(unsigned id=0;id<db::songs.count;++id) {
        const auto description=db::songs.find(cold,id)->description();
        if(cold.nonempty(description))std::cout<<id<<' '<<retail::source(description)<<'\n';
    }
    for(unsigned i=0;i<db::usable_items.count;++i)assert(!cold.text(db::usable_items.row(cold,i)->description()).empty());
    const auto roster=db::physical_descriptions(cold);
    assert(std::ranges::count(roster,db::TextId{})==10);
    assert(db::is_physical_description(roster,retail::text_id(0x8a3600+0xff000)));
    assert(!db::is_physical_description(roster,retail::text_id(0x8a35f0+0xff000)));
    assert(!db::is_physical_description(roster,db::TextId{}));
    for(unsigned i=0;i<4;++i) {
        const auto speaker=db::recipe_speakers.find(cold,i).value();
        assert(cold.nonempty(speaker.missing()) && cold.nonempty(speaker.made()));
    }
    std::set<db::TextId> names,descriptions;
    for(unsigned i=0;i<340;++i) {
        const auto row=db::crystals.find(cold,226+i).value();
        assert(cold.nonempty(row.name()) && cold.nonempty(row.description()));
        assert(retail::text_id(retail::source(row.description()))==row.description());
        names.insert(row.name());descriptions.insert(row.description());
    }
    assert(names.size()==340 && descriptions.size()==335 && !observations);
}

int main(int argc,char **argv) {
    if(argc==12){installed_banks(argv+1);return 0;}
    if(argc==2){independent_tables();return 0;}
    assert(argc==1);
    Buffer ram(0xa79b88);
    const retail::Live live{{ram.data(),ram.size(),observe}};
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
    assert(skill->fields.matches(at) && !skill->fields.matches(at+1) && observations==before);
    assert(!db::skills.find(retail::Live{std::span(ram).first(at+23)},266));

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
    const auto selected=retail::recipe_variant_at(live,0x712fa0+64);
    assert(selected && selected->number==2 && selected->recipe.product()==99);
    assert(!retail::recipe_variant_at(live,0x712fa0+54) && !retail::recipe_variant_at(live,0x712fa0+63));
    assert(!retail::recipe_variant_at(live,0x70f088) && !retail::recipe_variant_at(live,0x712fa0+108*24+12));
    constexpr unsigned last=0x7056c8+339*68;
    store(last+64,0x8a3600+0xff000);
    store(at+20,0x8a3600+0xff000);store(0x8a3600+0xff000,0x5678);
    store(0x8bc0b0+4*4,0xa79b80);store(0xa79b80,0x6382);
    const Buffer image(ram.begin()+0xff000,ram.end());
    const auto cold=retail::from_image(image);
    const auto suffix=db::enemy_suffixes.find(cold,4)->text();
    assert(cold.text(suffix).size()==3 && retail::source(suffix)==db::enemy_suffixes.find(live,4)->text());
    assert(retail::text_id(0xa79b5f)==db::TextId{} && retail::text_id(0xa79b88)==db::TextId{});
    assert(retail::from_image(std::span(image).first(image.size()-1)).text(suffix).empty());
    const auto description=retail::text_id(0x8a3600+0xff000);
    const auto frozen=db::crystals.find(cold,565);
    const auto current=db::crystals.find(live,565);
    const auto snapshot=observations;
    assert(frozen && frozen->description()==description && !db::crystals.find(cold,566));
    assert(db::physical_descriptions(cold).front()==description && observations==snapshot);
    assert(current && current->fields.unchanged(frozen->fields) && observed_at==last && observed_size==68);
    store(last+12,3,2);
    assert(!current->fields.unchanged(frozen->fields) && current->slot()==3 && frozen->slot()==0);
    store(0x6f2620+170*64,0x838383);
    assert(db::enemies.find(live,170)->name()==0x838383 && !db::enemies.find(live,171));

    // Python checks these extents against the actual installed bank directory.
    auto emit=[](const char *bank,db::Bytes retail::Banks::*member) {
        for(const auto &extent:retail::extents)if(extent.bank==member)
            std::cout<<bank<<' '<<extent.start<<' '<<extent.size<<'\n';
    };
    emit("skills",&retail::Banks::skills);emit("enemies",&retail::Banks::enemies);emit("songs",&retail::Banks::songs);
    emit("recipes",&retail::Banks::recipes);emit("crystals",&retail::Banks::crystals);
    emit("items",&retail::Banks::items);emit("cards",&retail::Banks::cards);
    for(const auto &pool:retail::pools)if(pool.bank==&retail::Banks::strings)
        std::cout<<"strings "<<pool.start<<' '<<pool.end-pool.start<<'\n';
    unsigned next_id=0;
    auto family=[&](unsigned address,auto table,unsigned name_offset) {
        assert(table.first_id==next_id);
        for(unsigned id=table.first_id;id<table.end_id();++id) {
            store(address+(id-table.first_id)*table.stride+name_offset,id+1);
            assert(table.find(live,id)->name()==id+1);
        }
        next_id=table.end_id();
    };
    family(0x711d90,db::accessories,0);family(0x711150,db::armor,0);family(0x712eb0,db::key_items,0);
    family(0x712a70,db::materials,0);family(0x712650,db::compound_items,0);family(0x70f088,db::usable_items,0);
    family(0x710288,db::weapons,0);family(0x7056c8,db::crystals,0);family(0x6eab18,db::recipe_cards,12);
    family(0x6eb1d8,db::monster_cards,16);family(0x6ebd78,db::character_cards,48);family(0x6ec328,db::secret_cards,12);
    assert(next_id==925 && db::money_id==925);
}
