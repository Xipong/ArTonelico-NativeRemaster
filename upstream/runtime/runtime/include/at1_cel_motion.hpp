#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <unordered_map>
#include <vector>

// The HSE artist can put an entire pose in a single atlas cell. Estimate
// motion in local texel coordinates before the camera and billboard apply.
// Only opaque ink participates in matching. Never filter two poses together.
namespace ps2::hse_motion {
struct Offset {
    float x{},y{};
    Offset operator+(Offset b) const {return {x+b.x,y+b.y};}
    Offset operator-(Offset b) const {return {x-b.x,y-b.y};}
    Offset operator*(float s) const {return {x*s,y*s};}
};
struct Plane {
    int w{},h{};
    std::vector<std::uint32_t> ink;
    // Keep the original target when chart sizes differ. The normalized
    // plane is for correspondence only, not a second quantization of art.
    int original_width{},original_height{};
    std::vector<std::uint32_t> original{};
    std::uint32_t get(int x,int y) const {
        return x<0 || y<0 || x>=w || y>=h ? 0 : ink[y*w+x];
    }
    std::uint32_t paint(Offset pos,int x,int y) const {
        if(original.empty())return get(x,y);
        if(x<0 || y<0 || x>=w || y>=h)return 0;
        const auto u=std::clamp(int((pos.x+.5f)*original_width/w),0,original_width-1);
        const auto v=std::clamp(int((pos.y+.5f)*original_height/h),0,original_height-1);
        const auto color=original[v*original_width+u];
        return color>>24 ? color : 0;
    }
    template<class Cell>
    static Plane sample(std::span<const std::uint32_t> pixels,unsigned stride,Cell cell,int w,int h) {
        Plane result{w,h,{}};
        if(int(cell.w)!=w || int(cell.h)!=h) {
            result.original_width=int(cell.w);result.original_height=int(cell.h);
            result.original.reserve(cell.w*cell.h);
            for(unsigned y=0;y<cell.h;++y) {
                const auto row=pixels.subspan((cell.y+y)*stride+cell.x,cell.w);
                result.original.insert(result.original.end(),row.begin(),row.end());
            }
        }
        result.ink.reserve(w*h);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
            const auto v=cell.y+(2*y+1)*cell.h/(2*h),u=cell.x+(2*x+1)*cell.w/(2*w);
            const auto color=pixels[v*stride+u];
            result.ink.push_back(color>>24 ? color : 0);
        }
        return result;
    }
};
struct Grid {
    static constexpr int pitch=4;
    int cols{},rows{};
    std::vector<Offset> vectors;
    Offset at(int x,int y) const {
        return vectors[std::clamp(y,0,rows-1)*cols+std::clamp(x,0,cols-1)];
    }
    Offset sample(float x,float y) const {
        x=std::clamp(x/pitch,0.f,float(cols-1));y=std::clamp(y/pitch,0.f,float(rows-1));
        const int i=int(x),j=int(y);
        const float u=x-i,v=y-j;
        return (at(i,j)*(1-u)+at(i+1,j)*u)*(1-v)+(at(i,j+1)*(1-u)+at(i+1,j+1)*u)*v;
    }
    static int difference(std::uint32_t a,std::uint32_t b) {
        if(a==b)return 0;
        if(!a || !b)return 192;
        const auto channel=[&](unsigned shift) {return std::abs(int(a>>shift&255)-int(b>>shift&255));};
        return std::min(164,(channel(0)+channel(8)+channel(16))/2+channel(24));
    }
    // A wide search seeds a smaller overlapping patch. The neighbour term
    // disambiguates repeating armour highlights and untextured cloth.
    Grid(const Plane &a,const Plane &b):cols((a.w+pitch-1)/pitch+1),rows((a.h+pitch-1)/pitch+1),
            vectors(cols*rows) {
        std::vector<Offset> next(vectors.size());
        // Pad by the maximum search displacement (16+4+2), patch
        // radius (6) and grid rounding (4). In the inner loop a sample
        // becomes one table lookup, even on a transparent boundary.
        constexpr int border=32;
        const int pitch_px=b.w+2*border;
        std::vector<std::uint8_t> padded(pitch_px*(b.h+2*border));
        std::unordered_map<std::uint32_t,unsigned> colors{{0,0}};
        std::vector<std::uint32_t> palette{0};
        std::vector<std::uint8_t> source(a.ink.size());
        const auto encode=[&](std::uint32_t ink) {
            const auto [it,added]=colors.try_emplace(ink,unsigned(palette.size()));
            if(added)palette.push_back(ink);
            return std::uint8_t(it->second);
        };
        for(int y=0;y<a.h;++y)for(int x=0;x<a.w;++x) {
            source[y*a.w+x]=encode(a.get(x,y));
            padded[(y+border)*pitch_px+x+border]=encode(b.get(x,y));
        }
        const bool indexed=palette.size()<=256;
        const int count=indexed ? int(palette.size()) : 0;
        std::vector<std::uint8_t> scores(count*count);
        for(int i=0;i<count;++i)for(int j=0;j<count;++j)
            scores[i*count+j]=difference(palette[i],palette[j]);
        for(int scale:{4,2,1}) {
            for(int j=0;j<rows;++j)for(int i=0;i<cols;++i) {
                const int x=i*pitch,y=j*pitch;
                const auto centre=at(i,j);
                const auto mean=(at(i-1,j)+at(i+1,j)+at(i,j-1)+at(i,j+1))*.25f;
                const int stride=scale==4 ? 3 : scale;
                const int radius=scale==4 ? 4 : 2;
                int best=10000000;
                int row[25]{};
                if(indexed)for(int v=-2;v<=2;++v)for(int u=-2;u<=2;++u) {
                    const int px=x+u*stride,py=y+v*stride;
                    if(px>=0 && px<a.w && py>=0 && py<a.h)
                        row[(v+2)*5+u+2]=count*source[py*a.w+px];
                }
                Offset vector{};
                const auto check=[&](int dx,int dy) {
                    const float mx=dx-mean.x,my=dy-mean.y;
                    int error=int((mx*mx+my*my)*(scale==4 ? 2 : 8));
                    if(indexed) {
                        auto offset=(y+dy+border-2*stride)*pitch_px+x+dx+border-2*stride;
                        for(int k=0;k<25 && error<best;k+=5,offset+=stride*pitch_px)
                            for(int l=0;l<5;++l)error+=scores[row[k+l]+padded[offset+l*stride]];
                    } else for(int v=-2;v<=2 && error<best;++v)for(int u=-2;u<=2;++u) {
                        const int px=x+u*stride,py=y+v*stride;
                        error+=difference(a.get(px,py),b.get(px+dx,py+dy));
                    }
                    if(error<best) {best=error;vector={float(dx),float(dy)};}
                };
                check(int(centre.x),int(centre.y));
                for(int v=-radius;best && v<=radius;++v)for(int u=-radius;best && u<=radius;++u)
                    check(int(centre.x)+u*scale,int(centre.y)+v*scale);
                check(int(std::round(mean.x)),int(std::round(mean.y)));
                next[j*cols+i]=vector;
            }
            next.swap(vectors);
        }
        for(int j=0;j<rows;++j)for(int i=0;i<cols;++i)
            next[j*cols+i]=at(i,j)*.5f+(at(i+1,j)+at(i-1,j)+at(i,j+1)+at(i,j-1))*.125f;
        vectors.swap(next);
    }
};
// In a side-on stride the two boots may coincide in one cel and
// separate in the next. An image flow alone would give the shared pixels
// only one destination. Fit two articulated layers at the silhouette fork.
struct Stride {
    int w{},h{},fork{},split{},start{};
    float radius{},centre{};
    struct Foot {Offset pivot,tip;};
    Foot leg[2]{};
    std::vector<std::uint8_t> support;
    bool open{};
    Stride(const Plane &p,bool single):w(p.w),h(p.h) {
        if(!single || w<28 || h<40 || h<w || h>3*w)return;
        // A fork must have support on both sides, persist over several
        // rows and end in the bottom fifth of the drawing.
        int best=0;
        for(int x=w/4;x<3*w/4;++x) {
            int run=0,base=0;
            for(int y=h*3/5;y<h;++y) {
                if(p.get(x,y)) {run=0;continue;}
                int l=x-1,r=x+1;
                while(l>=0 && !p.get(l,y))--l;
                while(r<w && !p.get(r,y))++r;
                if(l<1 || r>=w-1) {run=0;continue;}
                if(!run)base=y;
                ++run;
                if(run<h/15 || y<h*4/5 || r-l<w/7 || base>h*5/6)continue;
                int score=run*4+(r-l)-std::abs(2*x-l-r);
                if(score>best) {best=score;fork=base;split=x;}
            }
        }
        open=best>0;
        if(!open) {fork=h*2/3;split=w/2;}
        float xsum=0,n=0;
        for(int y=fork-2;y<=fork;++y)for(int x=std::max(0,split-w/5);x<=std::min(w-1,split+w/5);++x)
            if(p.get(x,y)) {xsum+=x;++n;}
        if(!n) {open=false;return;}
        centre=open ? float(split) : xsum/n;
        start=fork-std::max(2,h/24);
        for(int i=0;i<2;++i) {
            int s=i ? 1 : -1;
            auto &foot=leg[i];
            foot.pivot={centre+s*w*.078f,float(start)};
            Offset mass{};
            float total=0;
            for(int y=fork;y<h;++y)for(int x=0;x<w;++x) {
                if(open && ((x>=split)!=bool(i)))continue;
                if(!p.get(x,y) || (!open && std::abs(x-centre)>w*.22f))continue;
                const float weight=float((y-start)*(y-start));
                mass=mass+Offset{float(x),float(y)}*weight;total+=weight;
            }
            if(total<1) {centre=0;open=false;return;}
            foot.tip=mass*(1/total);
            if(!open)foot.tip.x+=s*w*.038f;
        }
        radius=leg[1].tip.x-leg[0].tip.x;
        // Only rotate ink which continues down into the leg. A glove
        // beside the hip can occupy the same rows as the upper thigh.
        if(open) {
            support.resize((fork-start)*w);
            for(int y=fork-1;y>=start;--y)for(int x=0;x<w;++x) {
                if(!p.get(x,y))continue;
                for(int u=std::max(0,x-1);u<=std::min(w-1,x+1);++u) {
                    if((u>=split)!=(x>=split))continue;
                    if(y+1==fork ? p.get(u,fork)!=0 : support[(y+1-start)*w+u]!=0) {
                        support[(y-start)*w+x]=1;
                        break;
                    }
                }
            }
        }
    }
    bool legs(int x,int y) const {
        if(y<start || x<0 || x>=w || y>=h)return false;
        if(open && y<fork && !support[(y-start)*w+x])return false;
        if(open && y>=fork && y>=h*3/4)return true;
        // A hanging cape or hand alongside the pelvis is a separate layer.
        const float reach=(open ? .29f : .24f)*w+std::max(0,y-start)*.25f;
        return std::abs(x-centre)<=reach;
    }
};
struct Swing {
    const Stride *chart{};
    float cosine{},sine{};
    Offset origin{},centre{};
    int index{};
    void bind(const Stride &source,const Stride &destination,int side,float t) {
        chart=&source;index=side;
        const auto &a=source.leg[side],&b=destination.leg[side];
        const auto u=a.tip-a.pivot,v=b.tip-b.pivot;
        const float angle=t*std::atan2(u.x*v.y-u.y*v.x,u.x*v.x+u.y*v.y);
        cosine=std::cos(angle);sine=std::sin(angle);
        origin=a.pivot;centre=origin+(b.pivot-origin)*t;
    }
    std::uint32_t get(const Plane &image,Offset p) const {
        const auto d=p-centre;
        const Offset source{origin.x+cosine*d.x+sine*d.y,origin.y-sine*d.x+cosine*d.y};
        const int x=int(std::floor(source.x+.5f)),y=int(std::floor(source.y+.5f));
        if((x>=chart->split)!=bool(index) || !chart->legs(x,y))return 0;
        return image.paint(source,x,y);
    }
};
// A trailing fabric edge and an extended glove have few interior
// features. Pair consecutive columns of the outline and move their
// centrelines, retaining the cel's painted contour and holes.
struct Outline {
    struct Band {float centre{},weight{};};
    std::vector<Band> bands;
    float head{};
    float crown{};
    Offset sleeve{};
    Outline(const Plane &p,bool single):bands(p.w) {
        if(!single)return;
        int count=0;
        for(int x=0;x<p.w;++x)for(int y=0;y<p.h/3;++y)if(p.get(x,y)) {
            head+=x;crown+=y;++count;
        }
        if(!count || p.h<40 || p.w<28 || p.w>p.h || p.h>3*p.w) {head=crown=0;return;}
        head/=count;crown/=count;
        const bool right=head<p.w*.44f,left=head>p.w*.56f;
        if(!right && !left)return;
        // The near arm can cross the far glove. Follow its concentration
        // of highlights independently of the trailing outline.
        float mass=0;
        for(int y=p.h/2;y<p.h*73/100;++y)for(int x=0;x<p.w;++x) {
            if((right ? x : p.w-1-x)>p.w*.57f)continue;
            auto c=p.get(x,y);
            if(!c)continue;
            const float light=((c&255)+((c>>8)&255)+((c>>16)&255))/765.f;
            const float weight=light*light*light*light;
            sleeve=sleeve+Offset{float(x),float(y)}*weight;
            mass+=weight;
        }
        sleeve=mass>p.w*p.h*.002f ? sleeve*(1/mass) : Offset{};
        for(int x=0;x<p.w;++x) {
            const bool cloth=right ? x>p.w*.59f : x<p.w*.41f;
            const bool glove=right ? x<p.w*.28f : x>p.w*.72f;
            if(!cloth && !glove)continue;
            int lo=p.h,hi=0;
            const int start=glove ? p.h*2/5 : p.h/4;
            const int stop=glove ? p.h*2/3 : p.h*4/5;
            for(int y=start;y<stop;++y) {
                if(p.get(x,y)) {lo=std::min(lo,y);hi=y;}
                else if(y>hi+2 && lo<=hi)break;
            }
            if(hi-lo<1)continue;
            const float edge=right ? float(x)/p.w : 1-float(x)/p.w;
            const float weight=std::clamp((cloth ? edge-.60f : .28f-edge)*5,0.f,1.f);
            bands[x]={(hi+lo)*.5f,weight};
        }
        // Fill short transparent gaps near a pointed cloth tip without
        // tearing a single column off the silhouette.
        for(int i=p.w*3/4;i<p.w-1;++i)if(!bands[i+1].weight)bands[i+1]=bands[i];
        for(int i=p.w/4;i>=1;--i)if(!bands[i-1].weight)bands[i-1]=bands[i];
    }
};
struct Pair {
    Plane a,b;
    Grid forward,back;
    Stride first_stride,last_stride;
    Outline first_edge,last_edge;
    Pair(Plane first,Plane second,bool single=true):a(std::move(first)),b(std::move(second)),
        forward(a,b),back(b,a),first_stride(a,single),last_stride(b,single),first_edge(a,single),last_edge(b,single) {
        constrain(forward,a,first_edge,last_edge,first_stride,last_stride,single);
        constrain(back,b,last_edge,first_edge,last_stride,first_stride,single);
    }
    // Mix landmarks into the *source* grid before sampling. Moving the
    // output of the inverse warp a second time can fold one texel over
    // its neighbour, especially at the elbow or a thin cloth edge.
    static void constrain(Grid &g,const Plane &p,const Outline &a,const Outline &b,
                          const Stride &from,const Stride &to,bool single) {
        const auto blend=[](Offset &v,Offset goal,float weight) {
            v=v+(goal-v)*std::clamp(weight,0.f,1.f);
        };
        for(int j=0;j<g.rows;++j)for(int i=0;i<g.cols;++i) {
            const int x=std::min(p.w-1,i*Grid::pitch),y=j*Grid::pitch;
            auto &v=g.vectors[j*g.cols+i];
            if(from.centre && to.centre && (from.open || to.open)) {
                const float weight=std::min(1.7f-std::abs(x-from.centre)/(.21f*p.w),
                                              1.6f-std::abs(y-from.start)/(.12f*p.h));
                blend(v,{to.centre-from.centre,float(to.start-from.start)},weight);
            }
            if(a.sleeve.x && b.sleeve.x) {
                const float weight=std::min(1.9f-std::abs(x-a.sleeve.x)/(.17f*p.w),
                                              1.9f-std::abs(y-a.sleeve.y)/(.10f*p.h));
                blend(v,b.sleeve-a.sleeve,weight);
            }
            const auto &l=a.bands[x],&r=b.bands[x];
            const float edge=std::min(l.weight,r.weight);
            blend(v,{0,r.centre-l.centre},edge*std::clamp((.36f-std::abs(y-l.centre)/p.h)*8,0.f,1.f));
            if(a.head && b.head)blend(v,{b.head-a.head,b.crown-a.crown},(.48f-float(y)/p.h)*10);
        }
        // Project each component onto bounded slopes. Use the midpoint
        // of the upper and lower envelopes so neither side wins. Min/max
        // preserve the first axis bound when processing the second axis.
        // Allow cloth to shear more than it can stretch. At half phase
        // even the worst row sum of the displacement Jacobian stays < 1.
        const float normal=(single ? .32f : .16f)*Grid::pitch;
        const float tangent=(single ? .78f : .28f)*Grid::pitch;
        auto upper=g.vectors;
        const auto line=[&](int start,int step,int length,float dx,float dy) {
            for(int j=1;j<length;++j) {
                const int k=start+j*step;
                const auto hi=upper[k-step],lo=g.vectors[k-step];
                upper[k].x=std::max(upper[k].x,hi.x-dx);
                upper[k].y=std::max(upper[k].y,hi.y-dy);
                g.vectors[k].x=std::min(g.vectors[k].x,lo.x+dx);
                g.vectors[k].y=std::min(g.vectors[k].y,lo.y+dy);
            }
        };
        for(int j=0;j<g.rows;++j) {
            line(j*g.cols,1,g.cols,normal,tangent);
            line((j+1)*g.cols-1,-1,g.cols,normal,tangent);
        }
        for(int i=0;i<g.cols;++i) {
            line(i,g.cols,g.rows,tangent,normal);
            line(i+(g.rows-1)*g.cols,-g.cols,g.rows,tangent,normal);
        }
        for(std::size_t k=0;k<upper.size();++k)g.vectors[k]=(g.vectors[k]+upper[k])*.5f;
    }
    static std::uint32_t warp(const Plane &p,const Grid &grid,Offset at,float t,const Stride *leg) {
        Offset source=at;
        for(int i=0;i<4;++i)source=at-grid.sample(source.x,source.y)*t;
        const int x=int(std::floor(source.x+.5f)),y=int(std::floor(source.y+.5f));
        if(leg && y>leg->fork && leg->legs(x,y))return 0;
        return p.paint(source,x,y);
    }
    void render(std::span<std::uint32_t> pixels,unsigned stride,unsigned left,unsigned top,float phase) const {
        const auto &s=first_stride,&e=last_stride;
        const bool wider=s.open && (!e.open || phase<.5f);
        const auto &wide=wider ? s : e,&narrow=wider ? e : s;
        const float t=wider ? phase : 1-phase;
        const bool swing=wide.open && narrow.centre && wide.radius>.26f*a.w &&
            t<(narrow.open ? .55f : .83f) && phase>0 && phase<1;
        const auto &h0=first_edge,&h1=last_edge;
        const Offset head=h0.head && h1.head ? Offset{h1.head-h0.head,h1.crown-h0.crown} : Offset{};
        Swing legs[2];
        if(swing)for(int i=0;i<2;++i)legs[i].bind(wide,narrow,i,t);
        for(int y=0;y<a.h;++y)for(int x=0;x<a.w;++x) {
            const Offset point{float(x),float(y)};
            auto ink=phase<.5f ? warp(a,forward,point,phase,swing ? &s : nullptr) :
                                  warp(b,back,point,1-phase,swing ? &e : nullptr);
            if(swing && y>=std::min(s.start,e.start)-4) {
                const auto &image=wider ? a : b;
                auto leg=legs[0].get(image,point);
                if(!leg)leg=legs[1].get(image,point);
                if(!ink)ink=leg;
            }
            pixels[(top+y)*stride+left+x]=ink;
        }
        // Backward mapping can sample a narrow cloth tip twice. Reject
        // detached one- or two-texel islands only on estimated silhouettes.
        if(!head.x && !head.y)return;
        if(phase<=0 || phase>=1)return;
        const auto read=[&](int x,int y) {
            return x>=0 && y>=0 && x<a.w && y<a.h && pixels[(top+y)*stride+left+x];
        };
        const auto neighbours=[&](int x,int y,int &other_x,int &other_y) {
            int count=0;
            for(int j=y-1;j<=y+1;++j)for(int i=x-1;i<=x+1;++i) {
                if((x==i && y==j) || !read(i,j))continue;
                if(++count==2)return count;
                other_x=i;other_y=j;
            }
            return count;
        };
        for(int y=a.h/3;y<a.h;++y)for(int x=0;x<a.w;++x)if(read(x,y)) {
            int u{},v{},du{},dv{};
            const int count=neighbours(x,y,u,v);
            if(!count || (count==1 && neighbours(u,v,du,dv)==1))
                pixels[(top+y)*stride+left+x]=0;
        }
    }
};
} // namespace ps2::hse_motion
