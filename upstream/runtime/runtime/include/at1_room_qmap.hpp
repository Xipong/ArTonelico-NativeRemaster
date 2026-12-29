#pragma once

#include "at1_geometry.hpp"
#include "at1_qmap_records.hpp"
#include "at1_room_visibility.hpp"
#include "at1_texture_manager.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace ps2::at1_room_qmap {

// Type 29 owns both the order and the actual placements. The original slot
// address is only the cursor shared with the remaining ordered source authors.
struct Tile {
    unsigned kind{},base_fog{},alternate_fog{},light_flags{};
    bool alternate{};

    [[nodiscard]] unsigned fog() const noexcept {return alternate ? alternate_fog : base_fog;}

    // The full-size writers leave their light selection in the source
    // mesh. Compact writers only consume their authored selection.
    void clear_light() const {
        if(!light_flags)return;
        const auto flags=ld8(light_flags);
        if(flags&1u)st8(light_flags,flags&~1u);
    }

    void select_light(std::uint8_t opacity) const {
        const auto flags=ld8(light_flags);
        if(!(flags&1u))st8(light_flags,flags|1u);
        const auto alpha=light_flags+8;
        if(ld8(alpha)!=opacity)st8(alpha,opacity);
    }
};

struct PlacedTile : Tile {
    unsigned texture{};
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
    std::vector<unsigned> costs{0};
    using Roster=at1_geometry::WorldRoomRoster;
    std::shared_ptr<const scene_source::RoomVisibility> visibility;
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
    mutable bool reset_bindings{};
    mutable MemberFlags boundaries;
    unsigned lighting{};

    void add(PlacedTile tile) {
        // 1B0218 setup, 15F730 and its admitted writer, then 1B02D8.
        // These charges mark the next remaining EE scheduler boundary.
        constexpr std::array<unsigned,5> ordinary_cost{219,235,188,188,187};
        boundaries.set(unsigned(tiles.size()),tile.fog()>>24!=255);
        auto it=std::ranges::lower_bound(textures,tile.texture,{},&TextureMembers::texture);
        if(it==textures.end() || it->texture!=tile.texture)it=textures.insert(it,{tile.texture,{}});
        it->members.push_back(unsigned(tiles.size()));
        lighting+=tile.kind<2;
        costs.push_back(costs.back()+ordinary_cost[tile.kind]);
        placements.push_back(std::move(tile.spatial));
        tiles.push_back(std::move(tile));
    }

    // The top of a block can be an inset diamond cut from the same
    // transparent sprite as its two sides. Extend its rear tip into the
    // top margin only when the side panels identify both shoulders.
    // The front edges, UV scale and the depth plane stay fixed.
    void restore_caps() {
        for(std::size_t i=2;i<placements.size();++i) {
            auto &top=placements[i];
            const auto &one=placements[i-2],&two=placements[i-1];
            const auto panel=[&](const auto &p) {
                const auto &g=*p.mesh.geometry;
                return p.kind==scene_source::qmap_quad && !p.atlas_cell && g.count==4 &&
                    g.topology==scene_source::WorldTopology::strip && !g.vertex_view &&
                    p.anchor[0]==top.anchor[0] && p.anchor[2]==top.anchor[2];
            };
            if(top.binding!=one.binding || top.binding!=two.binding ||
               !panel(top) || !panel(one) || !panel(two) || one.anchor!=two.anchor ||
               one.anchor[1]<=top.anchor[1])continue;
            const auto &v=top.mesh.geometry->vertices;
            const auto &a=v[0],&b=v[1],&c=v[2],&d=v[3];
            const float margin=b.uv[1],rise=a.uv[1]-margin;
            if(margin<=0 || margin>rise || b.uv[0]!=c.uv[0] || a.uv[1]!=d.uv[1] ||
               c.uv[1]-a.uv[1]!=rise || c.uv[0]-a.uv[0]!=d.uv[0]-c.uv[0] ||
               a.uv[0]>=c.uv[0] || b.local[1]>=a.local[1] || a.local[1]!=d.local[1] ||
               a.local[1]>=c.local[1] || b.local[0]!=c.local[0])continue;
            const auto sides=[&](const auto &left,const auto &right) {
                const auto &l=left.mesh.geometry->vertices,&r=right.mesh.geometry->vertices;
                return l[1].uv==c.uv && r[0].uv==c.uv && l[3].uv==r[2].uv &&
                    l[0].uv[0]<a.uv[0] && r[1].uv[0]>d.uv[0] &&
                    l[0].uv[1]<a.uv[1] && r[1].uv[1]<d.uv[1];
            };
            if(!sides(one,two) && !sides(two,one))continue;
            auto copy=std::make_shared<scene_source::WorldGeometry>(*top.mesh.geometry);
            auto &tip=copy->vertices[1];
            for(unsigned axis=0;axis<3;++axis)
                tip.local[axis]+=(b.local[axis]-c.local[axis])*(margin/(2*rise));
            tip.uv[1]=0;
            copy->variant=1ull<<32;
            top.mesh.geometry=std::move(copy);
        }
    }

    void seal() {
        for(unsigned i=0;i<textures.size();++i)
            for(auto member:textures[i].members)placements[member].binding=i;
        restore_caps();
        visibility=std::make_shared<const scene_source::RoomVisibility>(std::move(placements));
    }

    void appearance(unsigned member,std::uint8_t alpha) {
        auto &tile=tiles[member];
        tile.base_fog=(tile.base_fog&0xffffffu)|(unsigned(alpha)<<24);
        const auto binding=visibility->placement(member).binding;
        boundaries.set(member,textures[binding].unavailable || tile.fog()>>24!=255);
    }

    // Rooms can be registered before their texture table is filled.
    // Rebuilding a room after a checkpoint must produce the same mesh.
    static bool ordinary_texture(unsigned texture) {
        return ld16(texture+82)==1 && ld16(texture+16)<=1 && !(ld64(texture+32)&(1ull<<55));
    }

    bool accepts(unsigned member) const {
        const auto texture=textures[visibility->placement(member).binding].texture;
        // The image loader at 10CBD4 skips reserved handles below seven.
        return ordinary_texture(texture) && (texture>=at1_texture_manager::indexed_descriptor(7) ||
            at1_texture_manager::image_ready(texture));
    }

    static bool ready(unsigned texture) {
        return ordinary_texture(texture) && at1_texture_manager::image_ready(texture) &&
            (!ld16(texture+16) || (ld16(texture+304)==ld16(texture+306) &&
                                   at1_texture_manager::palette_ready(texture)));
    }

    void invalidate_texture(unsigned binding) const {
        if(draws && !textures[binding].dirty) {
            changed.push_back(binding);
            textures[binding].dirty=true;
        }
    }

    void refresh(std::shared_ptr<Roster> &edit,unsigned binding,bool available) const {
        const auto &source=textures[binding];
        const bool missing=!available;
        if(source.unavailable!=missing) {
            source.unavailable=missing;
            for(auto member:source.members)
                boundaries.set(member,missing || tiles[member].fog()>>24!=255);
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
        const bool reset=!draws || reset_bindings || device!=next_device;
        if(reset) {
            edit=std::make_shared<Roster>();
            edit->room=visibility;
            edit->bindings.resize(textures.size());
            reset_bindings=false;
            device=next_device;
        }
        const auto count=reset ? textures.size() : changed.size();
        for(unsigned i=0;i<count;++i) {
            const auto slot=reset ? i : changed[i];
            refresh(edit,slot,ready(textures[slot].texture));
            textures[slot].dirty=false;
        }
        changed.clear();
        const auto &current=edit ? *edit : *draws;
        const auto binding=current.room->placement(first).binding;
        if(!current.bindings[binding]) {
            const auto texture=textures[binding].texture;
            if(!at1_texture_manager::image_ready(texture)) {
                at1_texture_manager::ensure(c,texture,false,0,display);
                c.budget-=19+16+7; // 10CBD4, image upload, 10CD64
            }
            if(ld16(texture+16) &&
               (!at1_texture_manager::palette_ready(texture) || ld16(texture+304)!=ld16(texture+306))) {
                const auto bank=ld16(texture+304);
                at1_texture_manager::ensure(c,texture,true,bank,display);
                st16(texture+306,bank);
                c.budget-=14+27+6; // 10CD80, palette upload, 10CF28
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

    void append(PlacedTile tile) {
        if(order.empty() || !order.back().segment)segments.emplace_back();
        auto &segment=segments.back();
        order.push_back({unsigned(segments.size()),unsigned(segment.tiles.size())});
        segment.add(std::move(tile));
    }

    // Overlapping ground strips can have the same baseline but slightly
    // different depth gradients. Their alpha-tested fringes then cut through
    // one another. Only reconcile an isolated crossing bracketed by matching
    // neighbors on the same row. Keep the original draw order and depth bias.
    void seal() {
        struct Strip {
            scene_source::RoomPlacement *placement;
            float left,right,slope,bias;
            float correction{};
        };
        std::vector<Strip> strips;
        for(auto &segment:segments)for(auto &p:segment.placements) {
            const auto &mesh=*p.mesh.geometry;
            if(p.kind!=scene_source::qmap_quad || mesh.topology!=scene_source::WorldTopology::strip ||
               mesh.count!=4 || mesh.vertex_view || p.anchor[3]!=1.f)continue;
            const auto &v=mesh.vertices;
            const auto &a=v[0].local,&b=v[1].local,&c=v[2].local,&d=v[3].local;
            if(a[0]!=c[0] || b[0]!=d[0] || a[1]!=b[1] || c[1]!=d[1] ||
               a[2]!=b[2] || c[2]!=d[2] || a[1]>=0 || c[1]<=0 || a[0]>=b[0])continue;
            const float slope=(c[2]-a[2])/(c[1]-a[1]);
            if(slope>=-1.f || !std::isfinite(slope))continue;
            strips.push_back({&p,a[0],b[0],slope,a[2]-slope*a[1]});
        }
        // Both grid directions occur in isometric rooms. Sort temporary
        // references once at load time, never the authored placements.
        for(unsigned axis:{0u,2u}) {
            const auto key=[axis](const Strip &s) {
                const auto &p=s.placement->anchor;
                return std::array{p[1],p[2-axis],p[axis]};
            };
            std::ranges::sort(strips,{},key);
            for(std::size_t i=1;i+1<strips.size();++i) {
                const auto &l=strips[i-1],&r=strips[i+1];
                auto &m=strips[i];
                const auto a=key(l),b=key(m),c=key(r);
                if(a[0]!=c[0] || a[1]!=c[1])continue;
                const float left=b[2]-a[2],right=c[2]-b[2];
                if(left<=0 || right<=0 || left>=l.right-m.left || right>=m.right-r.left ||
                   std::abs(left-right)>left*.001f)continue;
                // Allow float reconstruction noise at the endpoints. A
                // step, different bias, or appreciably different ramp is
                // a separate surface and must keep its own occlusion.
                const float delta=std::abs(m.slope-l.slope);
                if(std::abs(l.slope-r.slope)>1e-5f || std::abs(m.bias-l.bias)>1e-4f ||
                   std::abs(m.bias-r.bias)>1e-4f || delta<=1e-5f || delta>std::abs(l.slope)/16.f)continue;
                // If both grid axes propose different planes, keep the source.
                m.correction=m.correction && std::abs(m.correction-l.slope)>1e-5f ? 0.f : l.slope;
            }
        }
        for(const auto &s:strips)if(s.correction) {
            auto &geometry=s.placement->mesh.geometry;
            auto copy=std::make_shared<scene_source::WorldGeometry>(*geometry);
            for(unsigned i=0;i<copy->count;++i) {
                auto &p=copy->vertices[i].local;
                p[2]=s.bias+s.correction*p[1];
            }
            copy->variant=std::bit_cast<unsigned>(s.correction);
            geometry=std::move(copy);
        }
        for(auto &segment:segments)segment.seal();
    }
};

inline std::optional<PlacedTile> ordinary(unsigned slot,unsigned kind,unsigned mesh,unsigned type,unsigned row,
                                   std::uint64_t lifetime) {
    using namespace at1_qmap_records;
    if(kind>=layouts.size() || !span(mesh,layouts[kind].bytes))return {};
    const auto &layout=layouts[kind];
    const auto handle=unsigned(ld16(mesh+layout.handle));
    const auto context=ld8(mesh+layout.handle+3);
    if(handle<5 || handle>=at1_texture_manager::count || context>1)return {};
    const auto texture=at1_texture_manager::indexed_descriptor(handle);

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
    if(kind<2)tile.light_flags=mesh+layout.flags;
    else tile.alternate=ld8(mesh+layout.flags)&1u;
    spatial.mesh={scene_source::field_qmap_resource|(std::uint64_t(kind)<<48)|mesh,lifetime,std::move(geometry)};
    spatial.instance=scene_source::field_qmap_resource|slot;
    std::memcpy(spatial.anchor.data(),ram_access_range(slot+16,sizeof spatial.anchor),sizeof spatial.anchor);
    if(!scene_source::finite(spatial.anchor))throw std::runtime_error("invalid room Qmap anchor");
    if(kind==4)spatial.alpha=ld8(mesh+25);
    spatial.primitive=unsigned((ld64(layout.tag+16*context)>>47)&0x7ff);
    if(type==50 && ld32(ld32(slot)+12)==50 && handle==ld16(row))
        if(const auto c=cell(ram_access_range(row,14)))spatial.atlas_cell=atlas_bounds(*spatial.mesh.geometry,*c);
    return tile;
}

} // namespace ps2::at1_room_qmap
