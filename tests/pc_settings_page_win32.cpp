// Headless Windows proof: the exact production GDI painter and bundled fonts.
// Outputs one bounded PPM; no SDL window, foreground input, or settings files.
#include "pc_settings_page_fonts.hpp"
#include <fstream>
#include <iostream>

struct ProbeFonts : pc_settings_page::Fonts {
    bool text(pc_settings_page::Canvas &c,std::u32string_view s,pc_settings_page::Rect r,int em,std::uint32_t color,bool serif,bool center) {
        if (Fonts::text(c,s,r,em,color,serif,center)) return true;
        std::cerr<<"Text refused at "<<em<<" px: ";
        for (char32_t ch:s) std::cerr<<std::hex<<unsigned(ch)<<' ';
        std::cerr<<std::dec<<'\n';
        return false;
    }
};

int wmain(int argc,wchar_t **argv) {
    if (argc!=3) return 2;
    ProbeFonts fonts;
    if (!fonts.open(std::filesystem::path(argv[1]))) {std::cerr<<"Bundled faces refused\n";return 3;}
    constexpr int w=2560,h=1440;
    const auto fitted=ps2::native_video::fit(w,h,false);
    if (fitted.x!=320 || fitted.y!=0 || fitted.width!=1920 || fitted.height!=1440) return 4;
    pc_settings_page::OutputPage p;
    p.view.available=p.view.output_page=true;p.view.width=w;p.view.height=h;p.view.fps=60;p.view.unchanged=true;
    p.view.audio_mode=0;p.view.audio_background=0;p.view.render_percent=100;p.view.next_widescreen=false;
    p.selected=0;p.opacity=128;
    const auto normal=p;
    pc_settings_page::Picture result;
    // Cover all production strings/tones at small and wide dimensions as well.
    for (const bool ru:{false,true}) for (unsigned section=0;section<4;++section) for (unsigned state=0;state<6;++state) {
        p=normal;
        p.view.advanced=(section&1)!=0;p.view.audio=(section&2)!=0;p.view.widescreen=true;
        p.view.next_widescreen=p.view.aspect_pending=p.view.render_pending=true;
        p.title_origin=true;p.selected=state==0?0:state%2?5:6;
        p.waiting=state==1;p.view.preview=state==2 || state==3;p.view.recovery=state==4;
        p.view.save_for_restart=state==5;p.view.unchanged=state==0;
        if (p.view.preview) std::snprintf(p.view.note.data(),p.view.note.size(),"Revert in 14 s: keep / cancel");
        if (!pc_settings_page::paint(result,960,600,p,ru,fonts)) {
            std::cerr<<"Paint refused section="<<section<<" state="<<state<<" locale="<<ru<<'\n';return 5;
        }
    }
    p=normal;
    if (!pc_settings_page::paint(result,w,h,p,true,fonts)) return 6;
    const auto &r=result.area;
    std::cout<<"Output="<<w<<'x'<<h<<" viewport="<<fitted.x<<','<<fitted.y<<','<<fitted.width<<','<<fitted.height
             <<" panel="<<r.x<<','<<r.y<<','<<r.width<<','<<r.height<<'\n';
    std::ofstream file(std::filesystem::path(argv[2]),std::ios::binary);
    file<<"P6\n"<<w<<' '<<h<<"\n255\n";
    // Neutral fill only in the fitted picture. The panel pixels themselves
    // are byte-for-byte what window.cpp uploads; this is not a game capture.
    std::vector<char> row(3*w);
    for(int y=0;y<h;++y) {
        for(int x=0;x<w;++x) {
            const std::uint32_t c=x<fitted.x || x>=fitted.x+fitted.width?0:
                x>=r.x && x<r.x+r.width && y>=r.y && y<r.y+r.height? result.rgba[std::size_t(y-r.y)*r.width+x-r.x]:0x443835u;
            row[3*x]=char(c);row[3*x+1]=char(c>>8);row[3*x+2]=char(c>>16);
        }
        file.write(row.data(),std::streamsize(row.size()));
    }
    return file?0:7;
}
