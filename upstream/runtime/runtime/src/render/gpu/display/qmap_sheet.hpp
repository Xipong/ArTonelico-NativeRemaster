#pragma once
#include "../hwdraw.hpp"
#include "native_atlas_cache.hpp"
#include "native_atlas_registration.hpp"
#include "at1_room_visibility.hpp"
#include "at1_scene_camera.hpp"
#include <cmath>
#include <optional>

namespace ps2::renderer::gpu::detail {

// Group QMap billboards by publication and camera. Shared atlas operations
// only see tiles admitted by the current room and its depth convention.
class QmapSheets {
    using Lease=hw::native_image::TextureLease;
    using Receipt=hw::native_image::SourceReceipt;
    using Cell=hw::native_image::AtlasCell;
    using Fill=hw::native_image::AtlasFill;
    hw::native_image::AtlasCache tiles_;
    hw::native_image::AtlasRegistration registration_;
    struct Panel {
        std::uint64_t instance{},lifetime{},camera{};
        scene_source::Vector anchor;
        scene_source::Basis billboard;
        hw::native_image::AtlasRect bounds{};
        float near_z{},far_z{};
        unsigned tint{},prim{};
        float fog{};
    };
    struct Entry {
        Panel panel;
        hw::native_image::AtlasTile tile;
        scene_source::ImageSource image_key,palette_key;
        Receipt pixels,palette;
        std::uint64_t last{},previous{};
    };
    std::vector<Entry> entries_;
    std::uint64_t frame_{};

    static bool compatible_depth(const Panel &a,const Panel &b,bool orthographic) {
        if(a.near_z==b.near_z && a.far_z==b.far_z)return true;
        // The Type 50 rectangle writer (EE 0x1b7f1c) stores the signed
        // height divided by 3.6 at the first corner and zero at the last.
        // A shorter terminal tile therefore has a different first depth.
        const auto ramp=[](const Panel &p) {
            const float expected=(p.bounds.top-p.bounds.bottom)/3.6f;
            return p.far_z==0.f && std::abs(p.near_z-expected)<=std::abs(expected)*1.e-5f;
        };
        return orthographic && ramp(a) && ramp(b);
    }

    static bool background_page(const Entry &e) {
        return hw::native_image::atlas_background(e.tile.source,e.tile.cell,e.tile.fill);
    }

    void align_cutout(hw::SceneWorldDraw &draw) {
        auto &d=draw.object;
        const auto &camera=d.source.camera;
        const auto &t=draw.native_image;
        const auto &mesh=*d.geometry;
        if(mesh.topology!=scene_source::WorldTopology::strip || mesh.count!=4 ||
           d.anchor[3]!=1.f || !scene_source::RoomAperture::orthographic(camera,d.billboard))return;
        // A background rectangle may carry a depth ramp. Under orthographic
        // projection its Z never enters the image registration. Inverting
        // the view rotation by transposition does require a rigid basis.
        if(!scene_camera::detail::rigid({camera.view[0],camera.view[1],camera.view[2]}))return;
        const auto cell=*d.atlas_cell;
        const auto [left,top,right,bottom]=cell;
        const auto a=mesh.vertex(0),b=mesh.vertex(1),c=mesh.vertex(2),z=mesh.vertex(3);
        if(a.uv!=std::array{float(left),float(top)} || z.uv!=std::array{float(right+1),float(bottom+1)} ||
           b.uv!=std::array{z.uv[0],a.uv[1]} || c.uv!=std::array{a.uv[0],z.uv[1]} ||
           a.local[0]!=c.local[0] || b.local[0]!=z.local[0] ||
           a.local[1]!=b.local[1] || c.local[1]!=z.local[1] ||
           a.local[0]>=b.local[0] || a.local[1]>=c.local[1] || a.local[2]==b.local[2])return;
        std::optional<std::array<float,2>> correction;
        Lease view;
        for(const auto &e:entries_) {
            const auto &p=e.panel;
            if(e.last!=d.frame || p.instance==d.instance || !background_page(e) || p.camera!=camera.identity ||
               p.billboard!=d.billboard || p.anchor[3]!=1.f ||
               p.tint!=d.tint || p.fog!=d.fog || !e.pixels.current() || !e.palette.current())continue;
            std::array<double,2> delta{double(a.local[0])-p.bounds.left,double(a.local[1])-p.bounds.top};
            for(unsigned axis=0;axis<2;++axis)for(unsigned j=0;j<3;++j)
                delta[axis]+=(double(d.anchor[j])-p.anchor[j])*camera.view[j][axis];
            const auto match=registration_.align(t,e.tile.source,cell,p.bounds,
                {z.local[0]-a.local[0],z.local[1]-a.local[1]},delta);
            if(!match)continue;
            if(correction)return; // competing background layers
            correction=match->correction;
            view=match->view;
        }
        if(!correction)return;
        // Rotate the camera-plane correction back to world coordinates.
        // Leave the immutable mesh, depth slopes and alpha chart untouched.
        for(int j=0;j<3;++j)
            d.anchor[j]+=(*correction)[0]*camera.view[j][0]+(*correction)[1]*camera.view[j][1];
        if(view)bind_view(draw,view,left,top);
    }

    std::optional<Panel> panel(hw::SceneWorldDraw &draw) {
        const auto &d=draw.object;
        const auto &s=draw.setup;
        const auto &t=draw.native_image;
        constexpr unsigned linear_fst=2u|16u|16384u;
        if(!t || draw.replacement || draw.mip_policy || d.program || d.floor_plane_count ||
           d.source.version!=scene_source::qmap_version ||
           d.space!=scene_source::WorldSpace::billboard || d.panorama_edge!=scene_source::PanoramaEdge::none ||
           !d.atlas_cell || d.uv_transform!=std::array{1.f,1.f,0.f,0.f} ||
           !d.geometry || (s[0]&linear_fst)!=linear_fst ||
           ((s[0]&8u) && ((s[7]>>12)&255u)!=0x44u) ||
           ((s[7]>>24)&15u)!=5 || !d.image_source || !d.palette_source ||
           !hw::native_image::atlas_cell(t,*d.atlas_cell))return {};
        if(d.source.kind==scene_source::qmap_quad) {
            if(t->images[0]->format==gs::PSMT8)align_cutout(draw);
            return {};
        }
        if(d.source.kind!=scene_source::qmap_rectangle ||
           d.geometry->topology!=scene_source::WorldTopology::rectangle || d.geometry->count!=2)return {};
        const auto [left,top,right,bottom]=*d.atlas_cell;
        // A flat rectangle may submit the bottom-right endpoint first.
        // Order the two references together and still require an ascending
        // cell-local UV chart. The shader keeps the original depth owner.
        const auto &first=d.geometry->vertex(0),&last=d.geometry->vertex(1);
        const bool reversed=first.local[0]>last.local[0] && first.local[2]==last.local[2];
        const auto &a=reversed?last:first,&b=reversed?first:last;
        if(a.uv[0]!=left || a.uv[1]!=top || b.uv[0]!=right+1 || b.uv[1]!=bottom+1 ||
           a.local[0]>=b.local[0] || a.local[1]>=b.local[1])return {};
        return Panel{d.instance,d.lifetime,d.source.camera.identity,d.anchor,d.billboard,{a.local[0],a.local[1],b.local[0],b.local[1]},
                      a.local[2],b.local[2],d.tint,d.prim,d.fog};
    }
public:
    void prune() {
        std::erase_if(entries_,[](const Entry &e) {
            return !e.pixels.current() || !e.palette.current();
        });
    }

    void bind(hw::SceneWorldDraw &draw,hw::native_image::Registry &registry) {
        auto &d=draw.object;
        if((d.resource&0xff00000000000000ull)!=scene_source::field_qmap_resource)return;
        const auto &t=draw.native_image;
        // A layer can publish every other field while a different one
        // is on screen in between. Remember this panel's own previous
        // publication, never an assumed tick rate or another layer's time.
        if(frame_!=d.frame) {
            if(frame_>d.frame)entries_.clear();
            frame_=d.frame;
            prune();
        }
        auto it=std::ranges::find(entries_,d.instance,[](const Entry &e){return e.panel.instance;});
        // An incompatible reuse supersedes the last picture of this instance
        // even when its old image and palette are still resident.
        const auto candidate=panel(draw);
        if(!candidate) {
            if(it!=entries_.end())entries_.erase(it);
            return;
        }
        const auto &p=*candidate;
        const auto &cell=*d.atlas_cell;
        // Distinct uploads can share an interned palette and texture lease.
        // A receipt still belongs to the source key used by this publication.
        if(it==entries_.end() || it->panel.lifetime!=p.lifetime || it->tile.source!=t || it->tile.cell!=cell ||
           it->image_key!=d.image_source || it->palette_key!=d.palette_source.image ||
           !it->pixels.current() || !it->palette.current()) {
            const auto pixels=registry.observe(d.image_source),palette=registry.observe(d.palette_source.image);
            if(pixels.image!=t->images[0] || !palette.image) {
                if(it!=entries_.end())entries_.erase(it);
                return;
            }
            if(it==entries_.end()) {
                // A complete room can issue over 170 rectangle placements
                // once individual atlas cells are included.
                if(entries_.size()<256) {
                    entries_.emplace_back();
                    it=entries_.end()-1;
                } else {
                    it=std::ranges::min_element(entries_,{},&Entry::last);
                    if(it->last==d.frame)return;
                }
            }
            // A new placement has no past. Frame zero is itself a valid sample.
            *it={p,tiles_.tile(t,cell),
                 d.image_source,d.palette_source.image,pixels.receipt,palette.receipt,d.frame,d.frame};
        }
        it->panel=p;
        if(it->last!=d.frame){it->previous=it->last;it->last=d.frame;}
        if(it->tile.fill==Fill::none)return;
        const bool ortho=scene_source::RoomAperture::orthographic(d.source.camera,d.billboard);
        hw::native_image::AtlasNeighbors neighbors(tiles_,it->tile,p.bounds);
        for(auto &e:entries_) {
            const auto &q=e.panel;
            if(&e==&*it || (e.last!=d.frame && e.last!=it->previous) ||
               e.tile.fill==Fill::none || !e.pixels.current() || !e.palette.current() ||
               p.camera!=q.camera || p.anchor!=q.anchor || p.billboard!=q.billboard ||
               p.tint!=q.tint || p.fog!=q.fog ||
               p.prim!=q.prim || !compatible_depth(p,q,ortho))continue;
            if(!neighbors.consider(e.tile,q.bounds))return;
        }
        if(auto view=neighbors.resolve())bind_view(draw,view,cell[0],cell[1]);
    }
private:
    static void bind_view(hw::SceneWorldDraw &draw,const Lease &view,int left,int top) {
        auto &d=draw.object;
        auto &s=draw.setup;
        // Bias the continuous FST chart by one; REGION_CLAMP names all
        // physical taps, including those outside the original power of two.
        // Keep the authored PSM. Material preparation applies the original
        // indexed image's padding rule to the direct-color view as well.
        draw.native_image=view;
        d.uv_transform={1.f,1.f,1.f-float(left),1.f-float(top)};
        // An offset of (1,1) leaves an identity transform, so the
        // material may also consult the bounds of this new physical view.
        d.atlas_cell=Cell{0,0,int(view->width)-1,int(view->height)-1};
        s[7]=(s[7]&~(15u<<24))|(10u<<24);
        s[18]=(view->width-1)<<16;s[19]=(view->height-1)<<16;
    }
};

} // namespace ps2::renderer::gpu::detail
