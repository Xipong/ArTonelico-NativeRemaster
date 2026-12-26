#pragma once
#include "../hwdraw.hpp"
#include "../native_image_binding.hpp"
#include "../qmap_alpha_support.hpp"
#include <bitset>
#include <cmath>
#include <optional>

namespace ps2::renderer::gpu::detail {

// A background is emitted as independent, ordered, full-image billboards.
// A clamp on either tile alone freezes the last half texel on its side of
// the joint. Carry a one-texel RGB apron in the decoded view, *not* in the
// transfer, so a different use of the same image still sees its own chart.
class QmapSheets {
    using Lease=hw::native_image::TextureLease;
    using Receipt=hw::native_image::SourceReceipt;
    using Signature=std::array<std::array<std::uint64_t,2>,9>;
    enum class Fill {none,rectangle,contour};
    using Edge=std::bitset<512>;
    struct Panel {
        std::uint64_t instance{},lifetime{},camera{};
        scene_source::Vector anchor;
        scene_source::Basis billboard;
        float left{},top{},right{},bottom{},near_z{},far_z{};
        unsigned tint{},prim{};
        float fog{};
    };
    struct Entry {
        Panel panel;
        Lease source;
        scene_source::ImageSource image_key,palette_key;
        Receipt pixels,palette;
        Fill fill{};
        std::uint64_t last{},previous{};
        Signature apron{};
        Lease result;
    };
    std::vector<Entry> entries_;
    std::uint64_t frame_{};

    static Fill classify(const Lease &t) {
        // A terminal panel may have a clear suffix on its right/bottom.
        // Foreground contours instead need a local proof at every joint.
        // Neither kind can contain signed effects or unknown palette data.
        const auto &palette=*t->palette;
        unsigned width=0;
        bool ended=false,rectangle=true,opaque=false;
        for(unsigned y=0;y<t->height;++y) {
            unsigned filled=0;
            for(unsigned x=0;x<t->width;++x) {
                const auto index=t->images[0]->sample(y*t->width+x);
                const auto alpha=palette.entries[index]>>24;
                if(!palette.valid.test(index) || alpha>128)return Fill::none;
                if(alpha && filled++!=x)rectangle=false;
                if(alpha==128 && (!x || x+1==t->width || !y || y+1==t->height))opaque=true;
            }
            if(!y)width=filled;
            if(!filled)ended=true;
            else if(ended || filled!=width)rectangle=false;
        }
        if(rectangle && width)return Fill::rectangle;
        return opaque?Fill::contour:Fill::none;
    }

    static int side(float a,float b,unsigned samples,float c,float d,unsigned peer_samples) {
        if(a==c && b==d)return samples==peer_samples ? 1 : -1;
        if(a!=d && b!=c)return -1;
        // Exact shared edge, equal world units per texel. Compare the
        // cross-products in double without a division or guessed overlap.
        const auto lhs=(double(b)-a)*peer_samples,rhs=(double(d)-c)*samples;
        if(!std::isfinite(lhs) || !std::isfinite(rhs) || lhs<=0 || rhs<=0 ||
           std::abs(lhs-rhs)>std::min(lhs,rhs)*1.e-5)return -1;
        return a==d ? 0 : 2;
    }

    static unsigned color(const Lease &t,unsigned x,unsigned y) {
        return t->palette->entries[t->images[0]->sample(std::size_t(y)*t->width+x)];
    }
    static Edge shared_edge(const Entry &self,const Entry &peer,unsigned side) {
        Edge edge;
        if(self.fill==Fill::rectangle && peer.fill==Fill::rectangle)return edge.set();
        const auto &a=self.source,&b=peer.source;
        const bool horizontal=side==1 || side==7;
        const auto length=horizontal?a->width:a->height;
        for(unsigned i=0;i<length;++i) {
            const auto first=horizontal?color(a,i,side==1?0:a->height-1):color(a,side==3?0:a->width-1,i);
            const auto second=horizontal?color(b,i,side==1?b->height-1:0):color(b,side==3?b->width-1:0,i);
            if((first>>24)==128 && (second>>24)==128)edge.set(i);
        }
        // Each borrowed texel must belong to a complete opaque 2x2
        // footprint. A lone contact or translucent fringe keeps its clamp.
        return edge & ((edge<<1) | (edge>>1));
    }
    static Lease extend(const std::array<const Entry *,9> &neighbors) {
        using namespace hw::native_image;
        const auto &self=neighbors[4]->source;
        const auto w=self->width,h=self->height;
        std::array<Edge,9> edges{};
        bool joined=false;
        for(unsigned side:{1u,3u,5u,7u})if(neighbors[side]) {
            edges[side]=shared_edge(*neighbors[4],*neighbors[side],side);
            joined|=edges[side].any();
        }
        if(!joined)return {};
        auto pixels=std::make_shared<ImagePixels>();
        pixels->revision=publication_revision();
        pixels->samples.resize((w+2)*(h+2));
        for(unsigned y=0;y<h+2;++y)for(unsigned x=0;x<w+2;++x) {
            const unsigned col=x==0 ? 0 : x>w ? 2 : 1,row=y==0 ? 0 : y>h ? 2 : 1;
            const auto sx=std::clamp(x,1u,w)-1,sy=std::clamp(y,1u,h)-1;
            unsigned value=color(self,sx,sy);
            if(col!=1 || row!=1) {
                unsigned peer_col=edges[3+col][sy]?col:1;
                unsigned peer_row=edges[row*3+1][sx]?row:1;
                auto peer=neighbors[peer_row*3+peer_col];
                if(!peer && peer_col!=1 && peer_row!=1) {
                    peer=neighbors[3+peer_col];
                    peer_row=1;
                }
                // Alpha belongs to this layer, including AREF and depth.
                // Never import a transparent neighbor's hidden color.
                if(peer && peer!=neighbors[4] && (value>>24)) {
                    const auto &t=peer->source;
                    // Identical sample counts are required only along a
                    // coincident axis, not across the shared edge.
                    const unsigned tx=peer_col==1 ? sx : peer_col==0 ? t->width-1 : 0;
                    const unsigned ty=peer_row==1 ? sy : peer_row==0 ? t->height-1 : 0;
                    const auto adjacent=color(t,tx,ty);
                    if((adjacent>>24) && ((peer->fill==Fill::rectangle && neighbors[4]->fill==Fill::rectangle) ||
                       ((value>>24)==128 && (adjacent>>24)==128)))
                        value=(value&0xff000000u)|(adjacent&0xffffffu);
                }
            }
            pixels->samples[y*(w+2)+x]=value;
        }
        auto texture=std::make_shared<Texture>();
        texture->width=w+2;texture->height=h+2;
        texture->images[0]=std::make_shared<Image>(Image{pixels->revision,w+2,h+2,0,pixels});
        return texture;
    }
    static std::optional<Panel> panel(const hw::SceneWorldDraw &draw) {
        const auto &d=draw.object;
        const auto &s=draw.setup;
        const auto &t=draw.native_image;
        constexpr unsigned linear_fst=2u|16u|16384u;
        if(!t || draw.replacement || draw.mip_policy || d.program || d.floor_plane_count ||
           d.source.version!=scene_source::qmap_version || d.source.kind!=scene_source::qmap_rectangle ||
           d.space!=scene_source::WorldSpace::billboard || d.panorama_edge!=scene_source::PanoramaEdge::none ||
           !d.atlas_cell || d.uv_transform!=std::array{1.f,1.f,0.f,0.f} ||
           !d.geometry || d.geometry->topology!=scene_source::WorldTopology::rectangle ||
           d.geometry->count!=2 || (s[0]&linear_fst)!=linear_fst ||
           ((s[0]&8u) && ((s[7]>>12)&255u)!=0x44u) ||
           ((s[7]>>24)&15u)!=5 || !t->palette || t->levels!=1 || t->palette_format ||
           !t->images[0] || t->images[0]->format!=0x13 || !d.image_source || !d.palette_source)return {};
        const auto w=t->width,h=t->height;
        if(w<2 || h<2 || w>Edge{}.size() || h>Edge{}.size() || t->images[0]->width!=w || t->images[0]->height!=h ||
           *d.atlas_cell!=std::array{0,0,int(w)-1,int(h)-1})return {};
        // A flat rectangle may submit the bottom-right endpoint first.
        // Order the two references together and still require an ascending
        // full-image UV chart. The shader keeps the original depth owner.
        const auto &first=d.geometry->vertex(0),&last=d.geometry->vertex(1);
        const bool reversed=first.local[0]>last.local[0] && first.local[2]==last.local[2];
        const auto &a=reversed?last:first,&b=reversed?first:last;
        if(a.uv[0]!=0 || a.uv[1]!=0 || b.uv[0]!=w || b.uv[1]!=h ||
           a.local[0]>=b.local[0] || a.local[1]>=b.local[1])return {};
        return Panel{d.instance,d.lifetime,d.source.camera.identity,d.anchor,d.billboard,a.local[0],a.local[1],b.local[0],b.local[1],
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
        auto &s=draw.setup;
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
        const auto w=t->width,h=t->height;
        // Distinct uploads can share an interned palette and texture lease.
        // A receipt still belongs to the source key used by this publication.
        if(it==entries_.end() || it->panel.lifetime!=p.lifetime || it->source!=t ||
           it->image_key!=d.image_source || it->palette_key!=d.palette_source.image ||
           !it->pixels.current() || !it->palette.current()) {
            const auto pixels=registry.observe(d.image_source),palette=registry.observe(d.palette_source.image);
            if(pixels.image!=t->images[0] || !palette.image) {
                if(it!=entries_.end())entries_.erase(it);
                return;
            }
            if(it==entries_.end()) {
                if(entries_.size()<64) {
                    entries_.emplace_back();
                    it=entries_.end()-1;
                } else {
                    it=std::ranges::min_element(entries_,{},&Entry::last);
                    if(it->last==d.frame)return;
                }
            }
            // A new placement has no past. Frame zero is itself a valid sample.
            *it={p,t,d.image_source,d.palette_source.image,pixels.receipt,palette.receipt,
                 classify(t),d.frame,d.frame,{},{}};
        }
        it->panel=p;
        if(it->last!=d.frame){it->previous=it->last;it->last=d.frame;}
        if(it->fill==Fill::none)return;
        std::array<const Entry *,9> grid{};
        grid[4]=&*it;
        for(const auto &e:entries_) {
            const auto &q=e.panel;
            if(&e==&*it || (e.last!=d.frame && e.last!=it->previous) ||
               e.fill==Fill::none || !e.pixels.current() || !e.palette.current() ||
               p.camera!=q.camera || p.anchor!=q.anchor || p.billboard!=q.billboard ||
               p.tint!=q.tint || p.fog!=q.fog ||
               p.prim!=q.prim || p.near_z!=q.near_z || p.far_z!=q.far_z)continue;
            const int col=side(p.left,p.right,w,q.left,q.right,e.source->width);
            const int row=side(p.top,p.bottom,h,q.top,q.bottom,e.source->height);
            if(col<0 || row<0)continue;
            if(grid[3*row+col])return; // Ambiguous layer.
            grid[3*row+col]=&e;
        }
        if(!grid[1] && !grid[3] && !grid[5] && !grid[7])return;
        // A diagonal by itself does not join a layer across a vacant corner.
        for(unsigned i:{0u,2u,6u,8u})
            if(!grid[i/3*3+1] || !grid[3+i%3])grid[i]=nullptr;
        Signature signature{};
        for(unsigned i=0;i<9;++i)if(grid[i])
            signature[i]={grid[i]->source->images[0]->revision,grid[i]->source->palette->revision};
        // Cache a rejected contour as well. A new source or palette
        // revision changes the signature and rechecks the affected edges.
        if(it->apron!=signature) {
            it->result=extend(grid);
            it->apron=signature;
        }
        if(!it->result)return;
        // Bias the continuous FST chart by one; REGION_CLAMP names all
        // physical taps, including those outside the original power of two.
        // Preserve the indexed chart's zero-alpha padding rule when its
        // padded RGB is materialized into the direct-color view.
        if(!(s[0]&1024u) && hw::qmap_alpha_support::zero_opacity_is_inert(hw::pc_material::decode(s.data())))
            s[0]|=65536u;
        draw.native_image=it->result;
        d.uv_transform={1.f,1.f,1.f,1.f};
        s[7]=(s[7]&~(15u<<24))|(10u<<24);
        s[18]=(w+1)<<16;s[19]=(h+1)<<16;
    }
};

} // namespace ps2::renderer::gpu::detail
