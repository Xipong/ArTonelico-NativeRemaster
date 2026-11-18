#pragma once

#include "at1_system_menu.hpp"
#include "ps2/native_video.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace pc_settings_page {
using ps2::at1_system_menu::OutputPage;
using ps2::native_video::Rect;
struct Picture { Rect area{}; std::vector<std::uint32_t> rgba; };
using Box=at1::pc_settings::Box;

// Project the shared half-open hit boxes onto physical drawable pixels. Project
// edges, not extents, so adjacent regions never gain a rounding seam.
inline Rect pixels(Rect viewport, Box box) {
    const auto edge = [](int e,int size,int domain) {
        const auto normalized=(std::int64_t(e)*65536+domain-1)/domain;
        return int((normalized*size+65535)/65536);
    };
    const int x=edge(box[0],viewport.width,640*4), y=edge(box[1],viewport.height,448*4);
    return {viewport.x+x,viewport.y+y,edge(box[2],viewport.width,640*4)-x,edge(box[3],viewport.height,448*4)-y};
}

namespace style {
constexpr auto ink=0xfff6ecf9u, value=0xffd3edfdu, dim=0xffc1b9d9u;
constexpr auto gold=0xffb6d7f8u, edge=0xff946dadU, line=0xff693975u;
constexpr auto plate=0xff3b2543u, plate_alt=0xff412749u, track=0xff37203du;
constexpr auto focus_top=0xffa45480u, focus_bottom=0xff68305bu;
constexpr auto paper_top=0xff493153u, paper_bottom=0xff301f3bu;
constexpr auto action=0xff58345au, caution=0xffb9c8ffu;
}

class Canvas {
public:
    explicit Canvas(Picture &p):p_(p) {}
    void fill(Rect r,std::uint32_t color) {
        r=clip(r);
        for (int y=r.y;y<r.y+r.height;++y)
            std::fill_n(p_.rgba.data()+std::size_t(y)*p_.area.width+r.x,r.width,color);
    }
    void gradient(Rect r,std::uint32_t top,std::uint32_t bottom) {
        const auto cl=clip(r);
        for (int y=cl.y;y<cl.y+cl.height;++y) {
            const int a=y-r.y, n=std::max(1,r.height-1);
            std::uint32_t c=0xff000000u;
            for(unsigned s:{0u,8u,16u}) c|=std::uint32_t((((top>>s)&255)*(n-a)+((bottom>>s)&255)*a)/n)<<s;
            std::fill_n(p_.rgba.data()+std::size_t(y)*p_.area.width+cl.x,cl.width,c);
        }
    }
    void rim(Rect r,int t,std::uint32_t color) {
        fill({r.x,r.y,r.width,t},color);fill({r.x,r.y+r.height-t,r.width,t},color);
        fill({r.x,r.y,t,r.height},color);fill({r.x+r.width-t,r.y,t,r.height},color);
    }
    void ink(int x,int y,std::uint32_t color,unsigned coverage) {
        if (!coverage || x<0 || y<0 || x>=p_.area.width || y>=p_.area.height) return;
        auto &dst=p_.rgba[std::size_t(y)*p_.area.width+x];
        std::uint32_t c=0xff000000u;
        for (unsigned s:{0u,8u,16u}) c|=((((dst>>s)&255)*(64-coverage)+((color>>s)&255)*coverage+32)/64)<<s;
        dst=c;
    }
private:
    Rect clip(Rect r) const {
        const int x=std::clamp(r.x,0,p_.area.width), y=std::clamp(r.y,0,p_.area.height);
        return {x,y,std::clamp(r.x+r.width,x,p_.area.width)-x,std::clamp(r.y+r.height,y,p_.area.height)-y};
    }
    Picture &p_;
};

// Fonts supply direct device-pixel coverage. UI compositions (including QA)
// all use this same painter; no low-resolution intermediate is enlarged.
template<class Fonts> bool paint(Picture &out, int width, int height, const OutputPage &data, bool ru, Fonts &font) {
    using namespace style;
    if (data.opacity==0 || data.opacity>128 || data.selected>=at1::pc_settings::row_count) return false;
    const auto viewport=ps2::native_video::fit(width,height,data.view.widescreen);
    if (viewport.width<200 || viewport.height<150) return false;
    const auto layout=at1::pc_settings::output_layout(data.view.widescreen);
    const auto area=pixels(viewport,layout.panel);
    // Bound one upload even on arbitrarily large OS-reported sizes (the GPU
    // overlay binds one storage buffer); normal QHD/4K/8K are well below it.
    const auto count=std::uint64_t(area.width)*area.height;
    if (count>16'777'216) return false;
    out.area=area;out.rgba.resize(std::size_t(count));
    Canvas c(out);
    const auto unit=[&](int y) {return int((std::int64_t(y)*viewport.height+224)/448);};
    const auto u=[&](int y) {return std::max(1,unit(y));};
    const auto local=[&](Box b) {auto r=pixels(viewport,b);r.x-=area.x;r.y-=area.y;return r;};
    const auto panel=Rect{0,0,area.width,area.height};
    const auto text=[&](std::u32string_view s,Rect r,int em,std::uint32_t color,bool serif=false,bool center=false) {
        return font.text(c,s,r,u(em),color,serif,center);
    };
    const auto diamond=[&](int x,int y,int radius,std::uint32_t color) {
        for (int i=-radius;i<=radius;++i) {const int d=radius-std::abs(i);c.fill({x-d,y+i,2*d+1,1},color);}
    };
    c.gradient(panel,paper_top,paper_bottom);
    c.rim(panel,u(1),edge);
    c.rim({u(4),u(4),area.width-2*u(4),area.height-2*u(4)},u(1),line);
    c.fill({u(9),u(2),area.width-2*u(9),u(1)},gold);
    diamond(area.width-u(20),u(28),u(6),gold);
    diamond(area.width-u(34),u(28),u(3),edge);
    const auto content=at1::pc_settings::output_content(data.view,data.selected,data.waiting,data.title_origin,ru);
    const auto pad=u(19);
    bool ok=text(content.section,{pad,u(7),area.width-2*pad-u(20),u(21)},11,gold);
    ok &= text(content.title,{pad,u(25),area.width-2*pad-u(20),u(33)},24,ink,true);
    auto first=local(layout.rows[0]);
    c.fill({first.x,first.y-u(7),first.width,u(1)},edge);
    const auto show_adjust=!data.waiting&&!data.view.preview&&!data.view.recovery;
    const auto commands=ps2::at1_system_menu::row_commands(data.view.advanced,data.view.audio);
    for (unsigned i=0;i<content.rows.size();++i) {
        const auto r=local(layout.rows[i]);
        const bool selected=i==data.selected, field=i<5, nav=field && ps2::at1_system_menu::navigation_command(commands[i]);
        const auto &row=content.rows[i];
        if (selected) {
            c.gradient(r,focus_top,focus_bottom);
            c.rim(r,u(1),gold);
            c.fill({r.x,r.y,u(3),r.height},gold);
        } else {
            c.fill(r,field?(i%2?plate_alt:plate):i==5?action:plate);
            c.fill({r.x,r.y+r.height-u(1),r.width,u(1)},line);
        }
        const auto mid_y=r.y+r.height/2;
        if (selected) diamond(r.x+u(12),mid_y,u(3),gold);
        const auto x=r.x+u(22);
        const auto fg=selected?ink:field && !show_adjust?dim:ink;
        if (!field) {
            ok &= text(row.label,{x,r.y,r.x+r.width-x-u(8),r.height},15,i==5 && data.view.unchanged && show_adjust?dim:fg);
            continue;
        }
        const auto a=layout.arrows(i);
        const auto l=local(a[0]), right=local(a[1]);
        ok &= text(row.label,{x,r.y,l.x-x-u(row.restart?58:8),r.height},15,fg);
        if (row.restart) {
            const auto tag=ru ? (row.pending?U"Запуск*":U"Запуск") : (row.pending?U"Restart*":U"Restart");
            ok &= text(tag,{l.x-u(57),r.y,u(53),r.height},10,gold,false,true);
        }
        const bool adjustable=selected && show_adjust && !nav;
        if (!nav) c.fill({l.x,r.y+u(5),r.x+r.width-l.x-u(4),r.height-2*u(5)},selected?focus_bottom:track);
        ok &= text(row.value,{l.x+l.width,r.y,right.x-l.x-l.width,r.height},14,nav?gold:value,false,true);
        if (adjustable) {
            ok &= text(U"‹",l,20,gold,false,true);
            ok &= text(U"›",right,20,gold,false,true);
        } else if (nav) {
            ok &= text(U"›",right,18,gold,false,true);
        }
    }
    const auto last=local(layout.rows.back());
    const int ry=last.y+last.height+u(7);
    c.fill({first.x,ry-u(4),first.width,u(1)},edge);
    ok &= text(content.status,{pad,ry,area.width-2*pad,u(21)},12,data.view.preview||data.view.recovery?caution:ink);
    ok &= text(content.hint,{pad,ry+u(20),area.width-2*pad,u(16)},10,dim);
    if (!ok) return false;
    if(data.opacity<128) {
        const auto a=(data.opacity*255+64)/128;
        for(auto &color:out.rgba) color=(color&0x00ffffffu)|(a<<24);
    }
    return true;
}
} // namespace pc_settings_page
