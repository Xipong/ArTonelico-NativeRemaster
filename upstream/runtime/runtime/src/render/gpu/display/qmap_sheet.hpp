#pragma once
#include "../hwdraw.hpp"
#include "../native_image_binding.hpp"
#include "at1_room_visibility.hpp"
#include "at1_scene_camera.hpp"
#include <bitset>
#include <cmath>
#include <optional>

namespace ps2::renderer::gpu::detail {

// A background is emitted as ordered billboards, sometimes sharing an atlas.
// A clamp on either tile alone freezes the last half texel on its side of
// the joint. Carry a one-texel RGB apron in the decoded view, *not* in the
// transfer, so a different use of the same image still sees its own chart.
class QmapSheets {
    using Lease=hw::native_image::TextureLease;
    using Receipt=hw::native_image::SourceReceipt;
    using Cell=std::array<int,4>;
    struct Stamp {
        std::uint64_t pixels{},palette{};
        Cell cell{};
        bool operator==(const Stamp &) const = default;
    };
    using Signature=std::array<Stamp,9>;
    enum class Fill {pending,none,rectangle,contour};
    using Edge=std::bitset<512>;
    struct Panel {
        std::uint64_t instance{},lifetime{},camera{};
        scene_source::Vector anchor;
        scene_source::Basis billboard;
        float left{},top{},right{},bottom{},near_z{},far_z{};
        unsigned tint{},prim{};
        float fog{};
        Cell cell{};
        bool full{};
        unsigned width() const {return unsigned(cell[2]-cell[0]+1);}
        unsigned height() const {return unsigned(cell[3]-cell[1]+1);}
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

    static Fill classify(const Lease &t,const Cell &cell) {
        // A terminal panel may have a clear suffix on its right/bottom.
        // Foreground contours instead need a local proof at every joint.
        // Neither kind can contain signed effects or unknown palette data.
        const auto &palette=*t->palette;
        const auto [left,top,right,bottom]=cell;
        unsigned width=0;
        bool ended=false,rectangle=true,opaque=false;
        for(int y=top;y<=bottom;++y) {
            unsigned filled=0;
            for(int x=left;x<=right;++x) {
                const auto index=t->images[0]->sample(y*t->width+x);
                const auto alpha=palette.entries[index]>>24;
                if(!palette.valid.test(index) || alpha>128)return Fill::none;
                if(alpha && filled++!=unsigned(x-left))rectangle=false;
                if(alpha==128 && (x==left || x==right || y==top || y==bottom))opaque=true;
            }
            if(y==top)width=filled;
            if(!filled)ended=true;
            else if(ended || filled!=width)rectangle=false;
        }
        if(rectangle && width)return Fill::rectangle;
        return opaque?Fill::contour:Fill::none;
    }

    static bool compatible_depth(const Panel &a,const Panel &b,bool orthographic) {
        if(a.near_z==b.near_z && a.far_z==b.far_z)return true;
        // The Type 50 rectangle writer (EE 0x1b7f1c) stores the signed
        // height divided by 3.6 at the first corner and zero at the last.
        // A shorter terminal tile therefore has a different first depth.
        const auto ramp=[](const Panel &p) {
            const float expected=(p.top-p.bottom)/3.6f;
            return p.far_z==0.f && std::abs(p.near_z-expected)<=std::abs(expected)*1.e-5f;
        };
        return orthographic && ramp(a) && ramp(b);
    }

    static int side(float a,float b,unsigned samples,float c,float d,unsigned peer_samples,bool partial) {
        const double pitch=(double(b)-a)/samples,other=(double(d)-c)/peer_samples;
        if(!std::isfinite(pitch) || !std::isfinite(other) || pitch<=0 || other<=0 ||
           std::abs(pitch-other)>std::min(pitch,other)*1.e-5)return -1;
        // The writer scales the origin and extent separately before adding
        // them. Allow float roundoff well below a single 12.4 UV step.
        const double tolerance=std::min(pitch,other)/1024.;
        if(std::abs(double(a)-c)<=tolerance) {
            if(samples==peer_samples && std::abs(double(b)-d)<=tolerance)return 1;
            // A terminal atlas tile can stop early along the common edge.
            // Only coincident starts have a known one-to-one tap mapping.
            return partial && samples!=peer_samples ? 1 : -1;
        }
        if(std::abs(double(a)-d)<=tolerance)return 0;
        if(std::abs(double(b)-c)<=tolerance)return 2;
        return -1;
    }

    static unsigned color(const Lease &t,unsigned x,unsigned y) {
        return t->palette->entries[t->images[0]->sample(std::size_t(y)*t->width+x)];
    }
    static unsigned cell_color(const Entry &e,unsigned x,unsigned y) {
        return color(e.source,e.panel.cell[0]+x,e.panel.cell[1]+y);
    }
    // Continuous P8 backgrounds can carry soft gradients across whole
    // pages. A packed page, even a filled rectangle, needs local proof.
    static bool background_page(const Entry &e) {
        return e.panel.full && e.fill==Fill::rectangle && e.source->images[0]->format==0x13;
    }
    static Edge shared_edge(const Entry &self,const Entry &peer,unsigned side) {
        Edge edge;
        const auto &a=self.panel,&b=peer.panel;
        if(background_page(self) && background_page(peer))return edge.set();
        const bool horizontal=side==1 || side==7;
        const auto length=horizontal?std::min(a.width(),b.width()):std::min(a.height(),b.height());
        for(unsigned i=0;i<length;++i) {
            const auto first=horizontal?cell_color(self,i,side==1?0:a.height()-1):cell_color(self,side==3?0:a.width()-1,i);
            const auto second=horizontal?cell_color(peer,i,side==1?b.height()-1:0):cell_color(peer,side==3?b.width()-1:0,i);
            if((first>>24)==128 && (second>>24)==128)edge.set(i);
        }
        // Each borrowed texel must belong to a complete opaque 2x2
        // footprint. A lone contact or translucent fringe keeps its clamp.
        return edge & ((edge<<1) | (edge>>1));
    }
    static Lease extend(const std::array<const Entry *,9> &neighbors) {
        using namespace hw::native_image;
        const auto &self=*neighbors[4];
        const auto w=self.panel.width(),h=self.panel.height();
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
            unsigned value=cell_color(self,sx,sy);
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
                    const auto &p=peer->panel;
                    // The edge mask is bounded by both cells. Never read a
                    // neighbouring sprite from the unused part of a page.
                    const unsigned tx=peer_col==1 ? sx : peer_col==0 ? p.width()-1 : 0;
                    const unsigned ty=peer_row==1 ? sy : peer_row==0 ? p.height()-1 : 0;
                    const auto adjacent=cell_color(*peer,tx,ty);
                    if((adjacent>>24) && ((background_page(self) && background_page(*peer)) ||
                       ((value>>24)==128 && (adjacent>>24)==128)))
                        value=(value&0xff000000u)|(adjacent&0xffffffu);
                }
            }
            pixels->samples[y*(w+2)+x]=value;
        }
        return direct(std::move(pixels),w+2,h+2);
    }
    static Lease direct(std::shared_ptr<hw::native_image::ImagePixels> pixels,unsigned w,unsigned h) {
        using namespace hw::native_image;
        auto texture=std::make_shared<Texture>();
        texture->width=w;texture->height=h;
        texture->images[0]=std::make_shared<Image>(Image{pixels->revision,w,h,0,pixels});
        return texture;
    }
    // Some sloped depth masks repeat a piece of the painting underneath.
    // The mask's world anchor and the background grid were quantized
    // independently. Rounding the anchor alone can pick the wrong texel.
    using Offset=std::array<int,2>;
    struct Pair {
        std::array<std::uint64_t,4> revisions;
        Cell cell;
        Offset origin,limit;
        bool operator==(const Pair &) const = default;
    };
    struct Match {
        Pair pair;
        std::optional<Offset> shift;
        Lease view;
    };
    std::vector<Match> matches_;

    static std::optional<Offset> register_cell(const Lease &front,const Lease &back,const Pair &pair) {
        const auto [left,top,right,bottom]=pair.cell;
        // A mask can straddle two panels. Only the panel covering most of
        // its silhouette can establish a match, and only its own samples
        // can vote. Flat colours and ambiguous translations prove nothing.
        std::array<unsigned,9> hits{},overlap{};
        unsigned opaque=0;
        // Count distinct matched colours per translation. Multiple CLUT
        // entries can name one colour, and unrelated pixels cannot vote.
        std::array<std::array<unsigned,4>,9> colors{};
        std::array<unsigned,9> distinct{};
        for(int y=top;y<=bottom;++y)for(int x=left;x<=right;++x) {
            const auto index=front->images[0]->sample(y*front->width+x);
            const auto rgba=front->palette->entries[index];
            if(!front->palette->valid.test(index) || (rgba>>24)>128)return {};
            if((rgba>>24)!=128)continue;
            ++opaque;
            for(int j=pair.origin[1];j<=pair.limit[1];++j) {
                const unsigned v=y+j;
                if(v>=back->height)continue;
                for(int i=pair.origin[0];i<=pair.limit[0];++i) {
                    const unsigned u=x+i;
                    if(u>=back->width)continue;
                    const auto k=(j-pair.origin[1])*3+i-pair.origin[0];
                    ++overlap[k];
                    if(color(back,u,v)!=rgba)continue;
                    ++hits[k];
                    auto &n=distinct[k];
                    auto &values=colors[k];
                    if(n<values.size() && std::ranges::find(values,rgba)==values.end())
                        values[n++]=rgba;
                }
            }
        }
        const auto best=std::ranges::max_element(hits);
        const auto i=int(best-hits.begin());
        const auto covered=overlap[i];
        if(distinct[i]<4 || *best<16 || covered<=opaque/2 || *best*3<=covered*2)return {};
        *best=0;
        if(std::ranges::max(hits)>covered/2)return {};
        return Offset{pair.origin[0]+i%3,pair.origin[1]+i/3};
    }

    // A painted strip can extend one texel beyond any side of a cutout.
    // Require a clear separator from the next cell. At the texture boundary
    // there is no separator to inspect. Require a majority of exact matches
    // to the registered painting, with better support than repeating the rim.
    static Lease guard_view(const Lease &t,const Lease &back,const Cell &cell,Offset shift) {
        using namespace hw::native_image;
        const auto [left,top,right,bottom]=cell;
        const unsigned w=right-left+3,h=bottom-top+3;
        std::array<Edge,4> edges{}; // left, top, right, bottom
        for(int side=0;side<4;++side) {
            const int axis=side%2,along=1-axis,step=side<2?-1:1;
            const auto extent=axis?t->height:t->width;
            const int inside=cell[side],outside=inside+step;
            if(unsigned(outside)>=extent)continue;
            const bool boundary=unsigned(outside+step)>=extent;
            auto &edge=edges[side];
            Edge covered,hits,repeated;
            for(int i=cell[along];i<=cell[along+2];++i) {
                const auto sample=[&](int n) {
                    const auto index=t->images[0]->sample(axis?n*t->width+i:i*t->width+n);
                    return t->palette->valid.test(index) ? t->palette->entries[index] : 0xffffffffu;
                };
                if(!boundary && (sample(outside+step)>>24)!=0){edge.reset();break;}
                const auto guard=sample(outside);
                if((sample(inside)>>24)!=128 || (guard>>24)!=128)continue;
                if(boundary) {
                    const unsigned x=(axis?i:outside)+shift[0],y=(axis?outside:i)+shift[1];
                    if(x<back->width && y<back->height) {
                        const auto rgba=color(back,x,y);
                        covered.set(i);
                        hits.set(i,rgba==guard);
                        repeated.set(i,rgba==sample(inside));
                    }
                }
                edge.set(i);
            }
            edge&=(edge<<1)|(edge>>1);
            if(boundary) {
                const auto overlap=(covered&edge).count(),same=(hits&edge).count();
                if(overlap*2<=edge.count() || same<8 || same*2<=overlap || same<=(repeated&edge).count())
                    edge.reset();
            }
        }
        if(std::ranges::none_of(edges,[](const Edge &edge){return edge.any();}))return {};
        auto pixels=std::make_shared<ImagePixels>();
        pixels->revision=publication_revision();
        pixels->samples.resize(w*h);
        for(unsigned v=0;v<h;++v)for(unsigned u=0;u<w;++u) {
            auto y=std::clamp(top+int(v)-1,top,bottom);
            auto x=std::clamp(left+int(u)-1,left,right);
            // A corner is not proof of a diagonal neighbour. Extend only
            // one validated edge there and preserve the original alpha.
            if(!u && edges[0][y])--x;
            else if(u+1==w && edges[2][y])++x;
            else if(!v && edges[1][x])--y;
            else if(v+1==h && edges[3][x])++y;
            pixels->samples[v*w+u]=color(t,x,y);
        }
        return direct(std::move(pixels),w,h);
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
        if(left<0 || top<0 || left>=right || top>=bottom ||
           unsigned(right)>=t->width || unsigned(bottom)>=t->height)return;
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
            const auto &back=e.source;
            const std::array pitch{(p.right-p.left)/back->width,(p.bottom-p.top)/back->height};
            std::array<float,2> delta{};
            Offset origin{},limit{};
            bool overlap=true;
            for(int axis=0;axis<2;++axis) {
                const auto length=z.local[axis]-a.local[axis];
                const auto span=pitch[axis]*(z.uv[axis]-a.uv[axis]);
                if(!(std::abs(length-span)<=length*1.e-5f)){overlap=false;break;}
                double diff=double(a.local[axis])-(axis?p.top:p.left);
                for(int j=0;j<3;++j)diff+=(double(d.anchor[j])-p.anchor[j])*camera.view[j][axis];
                const double phase=diff/pitch[axis]-a.uv[axis];
                if(!(phase+z.uv[axis]>0 && phase+a.uv[axis]<(axis?back->height:back->width))) {
                    overlap=false;break;
                }
                // Include both neighbours at an integral phase. Camera
                // projection in float can drift across the integer by a
                // small fraction of a texel during a pan.
                constexpr double radius=1.001;
                origin[axis]=int(std::ceil(phase-radius));
                limit[axis]=int(std::floor(phase+radius));
                delta[axis]=float(phase);
            }
            if(!overlap)continue;
            // Relative phase is invariant under pans and zoom. Cache misses
            // as well as hits until an image, palette or search window changes.
            const Pair key{{t->images[0]->revision,t->palette->revision,
                             back->images[0]->revision,back->palette->revision},cell,origin,limit};
            auto match=std::ranges::find(matches_,key,&Match::pair);
            if(match==matches_.end()) {
                if(matches_.size()==128)matches_.erase(matches_.begin());
                const auto shift=register_cell(t,back,key);
                matches_.push_back({key,shift,shift?guard_view(t,back,cell,*shift):Lease{}});
                match=matches_.end()-1;
            }
            if(!match->shift)continue;
            if(correction)return; // competing background layers
            for(int axis=0;axis<2;++axis)delta[axis]=((*match->shift)[axis]-delta[axis])*pitch[axis];
            correction=delta;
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
           ((s[7]>>24)&15u)!=5 || !t->palette || t->levels!=1 || t->palette_format ||
           !t->images[0] || !d.image_source || !d.palette_source)return {};
        const auto format=t->images[0]->format;
        if(format!=0x13 && format!=0x14)return {};
        const auto w=t->width,h=t->height;
        if(w<2 || h<2 || w>Edge{}.size() || h>Edge{}.size() || t->images[0]->width!=w || t->images[0]->height!=h)return {};
        if(d.source.kind==scene_source::qmap_quad) {
            if(format==0x13)align_cutout(draw);
            return {};
        }
        if(d.source.kind!=scene_source::qmap_rectangle ||
           d.geometry->topology!=scene_source::WorldTopology::rectangle || d.geometry->count!=2)return {};
        const auto [left,top,right,bottom]=*d.atlas_cell;
        if(left<0 || top<0 || left>=right || top>=bottom ||
           unsigned(right)>=w || unsigned(bottom)>=h)return {};
        const bool full=*d.atlas_cell==Cell{0,0,int(w)-1,int(h)-1};
        // A flat rectangle may submit the bottom-right endpoint first.
        // Order the two references together and still require an ascending
        // cell-local UV chart. The shader keeps the original depth owner.
        const auto &first=d.geometry->vertex(0),&last=d.geometry->vertex(1);
        const bool reversed=first.local[0]>last.local[0] && first.local[2]==last.local[2];
        const auto &a=reversed?last:first,&b=reversed?first:last;
        if(a.uv[0]!=left || a.uv[1]!=top || b.uv[0]!=right+1 || b.uv[1]!=bottom+1 ||
           a.local[0]>=b.local[0] || a.local[1]>=b.local[1])return {};
        return Panel{d.instance,d.lifetime,d.source.camera.identity,d.anchor,d.billboard,a.local[0],a.local[1],b.local[0],b.local[1],
                      a.local[2],b.local[2],d.tint,d.prim,d.fog,*d.atlas_cell,full};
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
        const auto w=p.width(),h=p.height();
        // Distinct uploads can share an interned palette and texture lease.
        // A receipt still belongs to the source key used by this publication.
        if(it==entries_.end() || it->panel.lifetime!=p.lifetime || it->source!=t || it->panel.cell!=p.cell ||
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
            *it={p,t,d.image_source,d.palette_source.image,pixels.receipt,palette.receipt,
                 p.full?classify(t,p.cell):Fill::pending,d.frame,d.frame,{},{}};
        }
        it->panel=p;
        if(it->last!=d.frame){it->previous=it->last;it->last=d.frame;}
        if(it->fill==Fill::none)return;
        const bool ortho=scene_source::RoomAperture::orthographic(d.source.camera,d.billboard);
        std::array<const Entry *,9> grid{};
        std::bitset<9> blocked;
        grid[4]=&*it;
        for(auto &e:entries_) {
            const auto &q=e.panel;
            if(&e==&*it || (e.last!=d.frame && e.last!=it->previous) ||
               e.fill==Fill::none || !e.pixels.current() || !e.palette.current() ||
               p.camera!=q.camera || p.anchor!=q.anchor || p.billboard!=q.billboard ||
               p.tint!=q.tint || p.fog!=q.fog ||
               p.prim!=q.prim || !compatible_depth(p,q,ortho))continue;
            const bool partial=!p.full || !q.full;
            const int col=side(p.left,p.right,w,q.left,q.right,q.width(),partial);
            const int row=side(p.top,p.bottom,h,q.top,q.bottom,q.height(),partial);
            if(col<0 || row<0) {
                // A second, offset piece touching the same edge makes the
                // donor ambiguous. Leave that side clamped.
                if(partial) {
                    if((col==0 || col==2) && p.top<q.bottom && q.top<p.bottom)blocked.set(3+col);
                    if((row==0 || row==2) && p.left<q.right && q.left<p.right)blocked.set(3*row+1);
                }
                continue;
            }
            // Most atlas cells are independent sprites. Scan their alpha
            // only once, and only after finding a geometric neighbour.
            if(it->fill==Fill::pending)it->fill=classify(t,p.cell);
            if(it->fill==Fill::none)return;
            if(e.fill==Fill::pending)e.fill=classify(e.source,q.cell);
            if(e.fill==Fill::none)continue;
            const auto slot=unsigned(3*row+col);
            if(slot==4)return; // Two placements claim the centre itself.
            if(grid[slot])blocked.set(slot);
            else grid[slot]=&e;
        }
        // Competing donors on one side do not invalidate another joint.
        for(unsigned i=0;i<grid.size();++i)if(blocked[i])grid[i]=nullptr;
        if(!grid[1] && !grid[3] && !grid[5] && !grid[7])return;
        // A diagonal by itself does not join a layer across a vacant corner.
        for(unsigned i:{0u,2u,6u,8u})
            if(!grid[i/3*3+1] || !grid[3+i%3])grid[i]=nullptr;
        Signature signature{};
        for(unsigned i=0;i<9;++i)if(grid[i])
            signature[i]={grid[i]->source->images[0]->revision,grid[i]->source->palette->revision,grid[i]->panel.cell};
        // Cache a rejected contour as well. A new source or palette
        // revision changes the signature and rechecks the affected edges.
        if(it->apron!=signature) {
            it->result=extend(grid);
            it->apron=signature;
        }
        if(!it->result)return;
        bind_view(draw,it->result,p.cell[0],p.cell[1]);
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
