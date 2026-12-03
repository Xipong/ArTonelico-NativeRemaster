#pragma once

#include "at1_geometry.hpp"
#include "at1_qmap_records.hpp"
#include "at1_room_visibility.hpp"
#include "at1_texture_manager.hpp"
#include <algorithm>
#include <map>
#include <set>

namespace ps2::at1_room_qmap {

// Type 29 owns both the order and the actual placements. The original slot
// address is only the cursor shared with the remaining ordered source authors.
struct Tile {
    scene_source::WorldMeshResource mesh;
    scene_source::Vector anchor;
    std::optional<std::array<std::int32_t,4>> atlas_cell;
    std::uint64_t instance{};
    unsigned kind{},texture{},primitive{},base_fog{},alternate_fog{};
    std::uint8_t alpha=128;
    bool alternate{};

    [[nodiscard]] unsigned fog() const noexcept {return alternate ? alternate_fog : base_fog;}
};

struct Segment {
    std::vector<Tile> tiles;
    std::shared_ptr<const scene_source::RoomVisibility> visibility;
    std::vector<unsigned> costs{0};
    std::map<unsigned,std::vector<unsigned>> texture_members;
    mutable std::shared_ptr<const at1_geometry::WorldPlacementRoster> draws;
    mutable std::uint64_t device{};
    mutable std::set<unsigned> pending_textures;
    mutable std::set<unsigned> changed_textures;
    std::set<unsigned> effects;
    unsigned lighting{};

    void add(Tile tile) {
        // 1B0218 setup, 15F730 and its admitted writer, then 1B02D8.
        // These charges mark the next remaining EE scheduler boundary.
        constexpr std::array<unsigned,5> ordinary_cost{219,235,188,188,187};
        if(tile.fog()>>24!=255)effects.insert(unsigned(tiles.size()));
        texture_members[tile.texture].push_back(unsigned(tiles.size()));
        lighting+=tile.kind<2;
        costs.push_back(costs.back()+ordinary_cost[tile.kind]);
        tiles.push_back(std::move(tile));
    }

    void appearance(unsigned member,std::uint8_t alpha) {
        auto &tile=tiles[member];
        tile.base_fog=(tile.base_fog&0xffffffu)|(unsigned(alpha)<<24);
        if(tile.fog()>>24!=255)effects.insert(member);
        else effects.erase(member);
    }

    void seal() {
        std::vector<scene_source::RoomBounds> bounds;
        bounds.reserve(tiles.size());
        for(const auto &tile:tiles)
            bounds.push_back(scene_source::RoomBounds::placement(*tile.mesh.geometry,tile.anchor,(tile.primitive>>9)&1u));
        visibility=std::make_shared<const scene_source::RoomVisibility>(bounds);
    }

    static bool ready(unsigned texture) {
        return at1_texture_manager::image_ready(texture) &&
            (!ld16(texture+16) || (ld16(texture+304)==ld16(texture+306) &&
                                   at1_texture_manager::palette_ready(texture)));
    }

    static auto material(const Tile &tile) {
        const auto texture=tile.texture;
        scene_source::WorldDraw draw;
        draw.geometry=tile.mesh.geometry;
        draw.resource=tile.mesh.resource;
        draw.lifetime=tile.mesh.lifetime;
        draw.instance=tile.instance;
        draw.prim=tile.primitive;
        draw.source.version=scene_source::qmap_version;
        draw.source.kind=at1_qmap_records::rectangle(tile.kind) ? scene_source::qmap_rectangle : scene_source::qmap_quad;
        draw.source.anchor=tile.anchor;
        draw.tint=(draw.tint&0xffffffu)|(unsigned(tile.alpha)<<24);
        draw.atlas_cell=tile.atlas_cell;
        draw.tex0=ld64(texture+32);
        draw.image_source=at1_texture_manager::image_source(texture);
        draw.palette_source=at1_texture_manager::palette_source(texture,*draw.tex0);
        return std::make_shared<const scene_source::WorldDraw>(std::move(draw));
    }

    void invalidate_texture(unsigned texture) const {
        if(!texture)draws.reset();
        else if(draws)changed_textures.insert(texture);
    }

    void refresh_texture(at1_geometry::WorldPlacementRoster &next,unsigned texture) const {
        const auto available=ready(texture);
        for(const auto member:texture_members.at(texture)) {
            if(available) {
                next[member]=material(tiles[member]);
                pending_textures.erase(member);
            } else {
                next[member].reset();
                pending_textures.insert(member);
            }
        }
    }

    const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &bind(Cpu &c,unsigned display,unsigned first) const {
        const auto next_device=at1_tim2_transfer::publication_epoch.load(std::memory_order_acquire);
        if(!draws || device!=next_device) {
            auto next=std::make_shared<at1_geometry::WorldPlacementRoster>(tiles.size());
            pending_textures.clear();
            for(const auto &binding:texture_members)refresh_texture(*next,binding.first);
            draws=std::move(next);
            device=next_device;
            changed_textures.clear();
        } else if(!changed_textures.empty()) {
            auto next=std::make_shared<at1_geometry::WorldPlacementRoster>(*draws);
            for(auto texture:changed_textures)refresh_texture(*next,texture);
            draws=std::move(next);
            changed_textures.clear();
        }
        if(pending_textures.contains(first)) {
            const auto texture=tiles[first].texture;
            if(!at1_texture_manager::image_ready(texture))
                at1_texture_manager::ensure(c,texture,false,0,display);
            if(ld16(texture+16) &&
               (!at1_texture_manager::palette_ready(texture) || ld16(texture+304)!=ld16(texture+306))) {
                const auto bank=ld16(texture+304);
                at1_texture_manager::ensure(c,texture,true,bank,display);
                st16(texture+306,bank);
            }
            auto next=std::make_shared<at1_geometry::WorldPlacementRoster>(*draws);
            for(const auto member:texture_members.at(texture)) {
                (*next)[member]=material(tiles[member]);
                pending_textures.erase(member);
            }
            draws=std::move(next);
        }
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
    void append(Tile tile) {
        if(!contiguous)segments.emplace_back();
        auto &segment=segments.back();
        order.push_back({unsigned(segments.size()),unsigned(segment.tiles.size())});
        segment.add(std::move(tile));
        contiguous=true;
    }

    void seal() {
        for(auto &segment:segments)segment.seal();
    }
};

inline std::optional<Tile> ordinary(unsigned slot,unsigned kind,unsigned mesh,unsigned type,unsigned row,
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
    decode(*geometry,kind,PS2_RAM+mesh);
    geometry->revision=1;
    if(!scene_source::valid(*geometry))throw std::runtime_error("invalid room Qmap geometry");
    Tile tile;
    tile.kind=kind;
    tile.texture=texture;
    tile.base_fog=ld32(mesh+layout.fog);
    tile.alternate_fog=ld32(mesh+layout.fog+4);
    // The full-size forms get a fresh light choice; the compact forms have
    // an authored selection bit and do not enter the light callback.
    tile.alternate=kind>=2 && (ld8(mesh+layout.flags)&1u);
    tile.mesh={scene_source::field_qmap_resource|(std::uint64_t(kind)<<48)|mesh,lifetime,std::move(geometry)};
    tile.instance=scene_source::field_qmap_resource|slot;
    std::memcpy(tile.anchor.data(),PS2_RAM+slot+16,sizeof tile.anchor);
    if(!scene_source::finite(tile.anchor))throw std::runtime_error("invalid room Qmap anchor");
    if(kind==4)tile.alpha=ld8(mesh+25);
    tile.primitive=unsigned((ld64(layout.tag+16*context)>>47)&0x7ff);
    if(type==50 && ld32(ld32(slot)+12)==50 && handle==ld16(row))
        if(const auto c=cell(PS2_RAM+row))tile.atlas_cell=atlas_bounds(*tile.mesh.geometry,*c,rectangle(kind));
    return tile;
}

} // namespace ps2::at1_room_qmap
