#pragma once

#include "at1_geometry.hpp"
#include "at1_qmap_records.hpp"
#include "at1_room_visibility.hpp"
#include "at1_texture_manager.hpp"
#include <algorithm>
#include <bit>

namespace ps2::at1_room_qmap {

// Type 29 owns both the order and the actual placements. The original slot
// address is only the cursor shared with the remaining ordered source authors.
struct Tile {
    unsigned kind{},texture{},base_fog{},alternate_fog{};
    bool alternate{};

    [[nodiscard]] unsigned fog() const noexcept {return alternate ? alternate_fog : base_fog;}
};

struct PlacedTile : Tile {
    scene_source::RoomPlacement spatial;
};

// These flags delimit ordered runs. Source slots are already dense; changing
// fog or texture readiness need not allocate/erase a tree node for each tile.
class MemberFlags {
    std::vector<std::uint64_t> words_;
    unsigned marked_{};
public:
    void set(unsigned member,bool value) {
        const auto word=member/64;
        if(word>=words_.size()) {
            if(!value)return;
            words_.resize(word+1);
        }
        const auto mask=std::uint64_t{1}<<(member%64);
        if(bool(words_[word]&mask)==value)return;
        if(value){words_[word]|=mask;++marked_;}
        else {words_[word]&=~mask;--marked_;}
    }
    [[nodiscard]] unsigned next(unsigned member,unsigned end) const noexcept {
        if(!marked_ || member>=end)return end;
        auto word=member/64;
        if(word>=words_.size())return end;
        auto bits=words_[word]&(~std::uint64_t{}<<(member%64));
        while(!bits) {
            if(++word>=words_.size() || word*64>=end)return end;
            bits=words_[word];
        }
        return std::min(end,word*64+unsigned(std::countr_zero(bits)));
    }
};

struct Segment {
    std::vector<Tile> tiles;
    std::vector<scene_source::RoomPlacement> placements;
    std::shared_ptr<const scene_source::RoomVisibility> visibility;
    std::vector<unsigned> costs{0};
    using Roster=at1_geometry::WorldRoomRoster;
    std::shared_ptr<const at1_geometry::WorldRoomSegments> room;
    unsigned segment{};
    struct TextureMembers {
        unsigned texture;
        std::vector<unsigned> members;
        mutable bool dirty{},unavailable{};
    };
    // Sorted once as the authored room is registered. Slots in this array
    // are stable from the first bind until room retirement.
    std::vector<TextureMembers> textures;
    mutable std::shared_ptr<const Roster> draws;
    mutable std::uint64_t device{};
    mutable std::vector<unsigned> changed;
    mutable MemberFlags pending_textures;
    mutable bool reset_bindings{};
    MemberFlags effects;
    unsigned lighting{};

    void add(PlacedTile tile) {
        // 1B0218 setup, 15F730 and its admitted writer, then 1B02D8.
        // These charges mark the next remaining EE scheduler boundary.
        constexpr std::array<unsigned,5> ordinary_cost{219,235,188,188,187};
        effects.set(unsigned(tiles.size()),tile.fog()>>24!=255);
        auto it=std::ranges::lower_bound(textures,tile.texture,{},&TextureMembers::texture);
        if(it==textures.end() || it->texture!=tile.texture)it=textures.insert(it,{tile.texture,{}});
        it->members.push_back(unsigned(tiles.size()));
        lighting+=tile.kind<2;
        costs.push_back(costs.back()+ordinary_cost[tile.kind]);
        placements.push_back(std::move(tile.spatial));
        tiles.push_back(std::move(tile));
    }

    void appearance(unsigned member,std::uint8_t alpha) {
        auto &tile=tiles[member];
        tile.base_fog=(tile.base_fog&0xffffffu)|(unsigned(alpha)<<24);
        effects.set(member,tile.fog()>>24!=255);
    }

    void seal() {
        for(unsigned i=0;i<textures.size();++i)
            for(auto member:textures[i].members)placements[member].binding=i;
        visibility=std::make_shared<const scene_source::RoomVisibility>(std::move(placements));
    }

    static bool ready(unsigned texture) {
        return at1_texture_manager::image_ready(texture) &&
            (!ld16(texture+16) || (ld16(texture+304)==ld16(texture+306) &&
                                   at1_texture_manager::palette_ready(texture)));
    }

    void invalidate_texture(unsigned texture) const {
        if(!texture){reset_bindings=true;return;}
        if(!draws)return;
        const auto it=std::ranges::lower_bound(textures,texture,{},&TextureMembers::texture);
        if(it!=textures.end() && it->texture==texture && !it->dirty) {
            changed.push_back(unsigned(it-textures.begin()));
            it->dirty=true;
        }
    }

    void refresh(std::shared_ptr<Roster> &edit,unsigned binding,bool available) const {
        const auto &source=textures[binding];
        const bool missing=!available;
        if(source.unavailable!=missing) {
            source.unavailable=missing;
            for(auto member:source.members)pending_textures.set(member,missing);
        }
        std::optional<Roster::Binding> next;
        if(available) {
            const auto tex0=ld64(source.texture+32);
            next=Roster::Binding{tex0,at1_texture_manager::image_source(source.texture),
                                 at1_texture_manager::palette_source(source.texture,tex0)};
        }
        // Dirty is only a request to resample. Equal operands need neither a
        // new immutable roster nor a matching rebind on the render queue.
        if((edit ? edit->bindings[binding] : draws->bindings[binding])==next)return;
        if(!edit)edit=std::make_shared<Roster>(*draws);
        edit->bindings[binding]=std::move(next);
    }

    const std::shared_ptr<const Roster> &bind(Cpu &c,unsigned display,unsigned first) const {
        const auto next_device=at1_tim2_transfer::publication_epoch.load(std::memory_order_acquire);
        std::shared_ptr<Roster> edit;
        if(!draws || reset_bindings || device!=next_device) {
            edit=std::make_shared<Roster>();
            edit->room=visibility;
            edit->segments=room;
            edit->segment=segment;
            edit->bindings.resize(textures.size());
            reset_bindings=false;
            for(unsigned i=0;i<textures.size();++i) {
                refresh(edit,i,ready(textures[i].texture));
                textures[i].dirty=false;
            }
            changed.clear();
            device=next_device;
        } else if(!changed.empty()) {
            for(auto i:changed) {
                refresh(edit,i,ready(textures[i].texture));
                textures[i].dirty=false;
            }
            changed.clear();
        }
        const auto &current=edit ? *edit : *draws;
        const auto binding=visibility->placement(first).binding;
        if(!current.bindings[binding]) {
            const auto texture=textures[binding].texture;
            if(!at1_texture_manager::image_ready(texture))
                at1_texture_manager::ensure(c,texture,false,0,display);
            if(ld16(texture+16) &&
               (!at1_texture_manager::palette_ready(texture) || ld16(texture+304)!=ld16(texture+306))) {
                const auto bank=ld16(texture+304);
                at1_texture_manager::ensure(c,texture,true,bank,display);
                st16(texture+306,bank);
            }
            refresh(edit,binding,true);
        }
        if(edit)draws=std::move(edit);
        return draws;
    }
};

struct Plan {
    struct Entry { unsigned segment{}, member{}; };
    std::vector<Entry> order;
    std::vector<Segment> segments;
    bool contiguous{};

    void boundary() {
        order.emplace_back();
        contiguous=false;
    }
    void append(PlacedTile tile) {
        if(!contiguous)segments.emplace_back();
        auto &segment=segments.back();
        order.push_back({unsigned(segments.size()),unsigned(segment.tiles.size())});
        segment.add(std::move(tile));
        contiguous=true;
    }

    void seal() {
        auto geometry=std::make_shared<at1_geometry::WorldRoomSegments>();
        geometry->reserve(segments.size());
        for(auto &segment:segments) {
            segment.seal();
            segment.segment=unsigned(geometry->size());
            geometry->push_back(segment.visibility);
        }
        for(auto &segment:segments)segment.room=geometry;
    }
};

inline std::optional<PlacedTile> ordinary(unsigned slot,unsigned kind,unsigned mesh,unsigned type,unsigned row,
                                   std::uint64_t lifetime) {
    using namespace at1_qmap_records;
    if((type!=50 && type!=51) || kind>=layouts.size() || std::int16_t(ld16(row+14))>=256 ||
       !span(mesh,layouts[kind].bytes))return {};
    const auto &layout=layouts[kind];
    const auto handle=unsigned(ld16(mesh+layout.handle));
    const auto context=ld8(mesh+layout.handle+3);
    if(handle<5 || handle>=at1_texture_manager::count || context>1)return {};
    const auto texture=at1_texture_manager::indexed_descriptor(handle);
    if(ld16(texture+82)!=1 || ld16(texture+16)>1 || (ld64(texture+32)&(1ull<<55)))return {};

    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    decode(*geometry,kind,ram_access_range(mesh,layout.bytes));
    geometry->revision=1;
    if(!scene_source::valid(*geometry))throw std::runtime_error("invalid room Qmap geometry");
    PlacedTile tile;
    auto &spatial=tile.spatial;
    tile.kind=kind;
    spatial.kind=rectangle(kind) ? scene_source::qmap_rectangle : scene_source::qmap_quad;
    tile.texture=texture;
    tile.base_fog=ld32(mesh+layout.fog);
    tile.alternate_fog=ld32(mesh+layout.fog+4);
    // The full-size forms get a fresh light choice; the compact forms have
    // an authored selection bit and do not enter the light callback.
    tile.alternate=kind>=2 && (ld8(mesh+layout.flags)&1u);
    spatial.mesh={scene_source::field_qmap_resource|(std::uint64_t(kind)<<48)|mesh,lifetime,std::move(geometry)};
    spatial.instance=scene_source::field_qmap_resource|slot;
    std::memcpy(spatial.anchor.data(),ram_access_range(slot+16,sizeof spatial.anchor),sizeof spatial.anchor);
    if(!scene_source::finite(spatial.anchor))throw std::runtime_error("invalid room Qmap anchor");
    if(kind==4)spatial.alpha=ld8(mesh+25);
    spatial.primitive=unsigned((ld64(layout.tag+16*context)>>47)&0x7ff);
    if(type==50 && ld32(ld32(slot)+12)==50 && handle==ld16(row))
        if(const auto c=cell(ram_access_range(row,14)))spatial.atlas_cell=atlas_bounds(*spatial.mesh.geometry,*c,rectangle(kind));
    return tile;
}

} // namespace ps2::at1_room_qmap
