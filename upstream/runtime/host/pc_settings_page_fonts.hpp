#pragma once
#include "pc_settings_page.hpp"
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fstream>
#include <utility>
#endif

namespace pc_settings_page {
// Private bundled faces; render at the requested device em, independent of
// the legacy 24-pixel guest text tiles. No installed/system font fallback.
class Fonts {
public:
    Fonts()=default;
    Fonts(const Fonts&)=delete;
    Fonts& operator=(const Fonts&)=delete;
#ifdef _WIN32
    ~Fonts() { close(); }
    bool open(const std::filesystem::path &root) {
        close();
        dc_=CreateCompatibleDC(nullptr);
        ready_=dc_ && sans_.open(root/"mplusrounded1c/MPLUSRounded1c-Medium.ttf") &&
            serif_.open(root/"ptserifcaption/PT_Serif-Caption-Web-Regular.ttf") &&
            validate(sans_,U"АаAa↑↓←→‹›×…?") && validate(serif_,U"Настройки ПКPC Settings");
        if (!ready_) close();
        return ready_;
    }
    bool ready() const { return ready_; }
    bool text(Canvas &canvas,std::u32string_view line,Rect r,int em,std::uint32_t color,bool serif,bool center) {
        if (line.empty() || r.width<=0 || r.height<=0 || em<3) return true;
        const auto &face=serif?serif_:sans_;
        Text run{dc_};
        em=std::min(em,std::min(384,r.height));
        if (!run.select(face,em) || !run.measure(line)) return false;
        // Large external diagnostics remain bounded, and a narrow viewport
        // doesn't just scissor off the end of a setting value.
        if (run.width>r.width && em>=9) {
            const int smaller=std::max((em*4)/5,int(std::int64_t(em)*r.width/run.width));
            if (!run.select(face,smaller) || !run.measure(line)) return false;
        }
        if (run.width>r.width) {
            Glyph ellipsis{};
            if (!run.get(U'…',ellipsis)) return false;
            while (!run.glyphs.empty() && run.width+ellipsis.advance>r.width) {
                run.width-=run.glyphs.back().advance;run.glyphs.pop_back();
            }
            if (ellipsis.advance>r.width) return true;
            run.width+=ellipsis.advance;run.glyphs.push_back(ellipsis);
        }
        int x=r.x+(center?(r.width-run.width)/2:0);
        const int baseline=r.y+(r.height-run.metrics.tmHeight)/2+run.metrics.tmAscent;
        for (const auto &glyph:run.glyphs) {
            if (glyph.visible && glyph.metrics.gmBlackBoxX && glyph.metrics.gmBlackBoxY) {
                MAT2 identity{{0,1},{0,0},{0,0},{0,1}};
                GLYPHMETRICS m{};
                const auto format=GGO_GRAY8_BITMAP|GGO_GLYPH_INDEX;
                const auto size=GetGlyphOutlineW(dc_,glyph.index,format,&m,0,nullptr,&identity);
                if (!size || size==GDI_ERROR || size>1024*1024) return false;
                bitmap_.resize(size);
                if(GetGlyphOutlineW(dc_,glyph.index,format,&m,size,bitmap_.data(),&identity)!=size) return false;
                const auto pitch=(std::size_t(m.gmBlackBoxX)+3)&~std::size_t(3);
                if (pitch*m.gmBlackBoxY>size) return false;
                const int gx=x+m.gmptGlyphOrigin.x, gy=baseline-m.gmptGlyphOrigin.y;
                for (int j=std::max(0,r.y-gy);j<int(m.gmBlackBoxY)&&gy+j<r.y+r.height;++j)
                    for (int i=std::max(0,r.x-gx);i<int(m.gmBlackBoxX)&&gx+i<r.x+r.width;++i)
                        canvas.ink(gx+i,gy+j,color,std::min<unsigned>(64,bitmap_[pitch*j+i]));
            }
            x+=glyph.advance;
        }
        return true;
    }
private:
    struct Face {
        const wchar_t *name;
        int weight;
        std::vector<std::uint8_t> data;
        HANDLE handle{};
        bool open(const std::filesystem::path &p) {
            std::ifstream file(p,std::ios::binary|std::ios::ate);
            const auto n=file.tellg();
            if (n<=0 || n>16*1024*1024) return false;
            data.resize(std::size_t(n));file.seekg(0);
            if (!file.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(n))) return false;
            DWORD count=0;
            handle=AddFontMemResourceEx(data.data(),DWORD(data.size()),nullptr,&count);
            return handle && count;
        }
        void close() { if(handle)RemoveFontMemResourceEx(std::exchange(handle,nullptr));data.clear(); }
    };
    struct Glyph { WORD index{}; GLYPHMETRICS metrics{}; int advance{}; bool visible{}; };
    struct Text {
        explicit Text(HDC dc):dc(dc) {}
        Text(const Text&)=delete;
        HDC dc;
        HFONT font{};
        HGDIOBJ old{};
        TEXTMETRICW metrics{};
        std::vector<Glyph> glyphs;
        int width{};
        ~Text(){clear();}
        void clear() {
            if (old && old!=HGDI_ERROR) SelectObject(dc,old);
            if (font) DeleteObject(font);
            old=nullptr;font=nullptr;
        }
        bool select(const Face &face,int em) {
            clear();
            font=CreateFontW(-em,0,0,0,face.weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,
                CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,face.name);
            if (!font) return false;
            old=SelectObject(dc,font);
            return old && old!=HGDI_ERROR && GetTextMetricsW(dc,&metrics);
        }
        bool get(char32_t scalar,Glyph &out) const {
            const wchar_t ch=scalar<=0xffff?wchar_t(scalar):L'?';
            if (GetGlyphIndicesW(dc,&ch,1,&out.index,GGI_MARK_NONEXISTING_GLYPHS)!=1 || !out.index || out.index==0xffff)
                return false;
            MAT2 identity{{0,1},{0,0},{0,0},{0,1}};
            if (GetGlyphOutlineW(dc,out.index,GGO_METRICS|GGO_GLYPH_INDEX,&out.metrics,0,nullptr,&identity)==GDI_ERROR)
                return false;
            out.advance=out.metrics.gmCellIncX;
            // Some fonts report a nonzero metrics box for a blank despite
            // returning no bitmap. Retain the font's actual space advance.
            out.visible=ch!=L' ';
            return out.advance>0;
        }
        bool measure(std::u32string_view line) {
            width=0;glyphs.clear();
            for (const auto ch:line) {
                Glyph g;
                if (!get(ch,g)) return false;
                width+=g.advance;glyphs.push_back(g);
            }
            return true;
        }
    };
    bool validate(const Face &face,std::u32string_view required) {
        Text test{dc_};
        wchar_t name[64]{};
        if (!test.select(face,24) || !GetTextFaceW(dc_,64,name) || lstrcmpW(name,face.name) || test.metrics.tmWeight!=face.weight ||
            GetFontData(dc_,0,0,nullptr,0)!=face.data.size()) return false;
        std::vector<std::uint8_t> actual(face.data.size());
        return GetFontData(dc_,0,0,actual.data(),DWORD(actual.size()))==actual.size() && actual==face.data && test.measure(required);
    }
    void close() {
        ready_=false;
        if(dc_)DeleteDC(std::exchange(dc_,nullptr));
        sans_.close();serif_.close();
    }
    Face sans_{L"Rounded Mplus 1c Medium",500,{}}, serif_{L"PT Serif Caption",400,{}};
    HDC dc_{};
    std::vector<unsigned char> bitmap_;
    bool ready_{};
#else
    bool open(const std::filesystem::path &) { return false; }
    bool ready() const { return false; }
    bool text(Canvas &,std::u32string_view,Rect,int,std::uint32_t,bool,bool) { return false; }
#endif
};
} // namespace pc_settings_page
