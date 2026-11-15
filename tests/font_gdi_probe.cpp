// No HWND, no game, no font installation. Private GDI glyph contract probe.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <set>
#include <vector>

int wmain(int argc, wchar_t** argv) {
    if (argc != 7) { std::fprintf(stderr, "font face em baseline weight output.tiles\n"); return 2; }
    const int em = _wtoi(argv[3]), baseline = _wtoi(argv[4]), weight = _wtoi(argv[5]);
    if (em < 1 || em > 24 || baseline < 0 || baseline > 24) return 2;
    // GDI's file registration rejects this WSL UNC source on the observed host.
    // Read exact bytes, then register in-process memory; no font-cache install.
    FILE* input=_wfopen(argv[1],L"rb");
    if(!input) { std::fprintf(stderr,"font source open failed\n"); return 3; }
    std::fseek(input,0,SEEK_END); const long length=std::ftell(input); std::rewind(input);
    std::vector<unsigned char> font_bytes(length>0 ? std::size_t(length):0);
    const bool read_ok=length>0 && length<8000000 && std::fread(font_bytes.data(),1,font_bytes.size(),input)==font_bytes.size();
    std::fclose(input);
    DWORD registered=0;
    HANDLE registration=read_ok ? AddFontMemResourceEx(font_bytes.data(),DWORD(font_bytes.size()),nullptr,&registered):nullptr;
    if (!registration || !registered) { std::fprintf(stderr,"private memory registration failed %lu\n",GetLastError()); return 3; }
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = CreateFontW(-em, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, argv[2]);
    HGDIOBJ old = dc && font ? SelectObject(dc, font) : nullptr;
    bool pass = dc && font && old && old != HGDI_ERROR;
    wchar_t face[128]{}; TEXTMETRICW tm{};
    pass = pass && GetTextFaceW(dc,128,face) && std::wcscmp(face,argv[2]) == 0 && GetTextMetricsW(dc,&tm);
    if (!pass) std::fwprintf(stderr,L"font selection/substitution failure: wanted=%ls actual=%ls\n",argv[2],face);
    std::set<std::array<unsigned char,288>> distinct;
    std::vector<unsigned char> all;
    int xmin=24,ymin=24,xmax=0,ymax=0;
    std::printf("{\"private_registration_count\":%d,\"em_height_px\":%d,\"baseline_from_tile_top_px\":%d,\"requested_weight\":%d,\"text_metric_weight\":%ld,\"tm_ascent\":%ld,\"tm_descent\":%ld,\"glyphs\":[",registered,em,baseline,weight,tm.tmWeight,tm.tmAscent,tm.tmDescent);
    for (int i=0; pass && i<66; ++i) {
        const wchar_t ch = i<64 ? wchar_t(0x410+i) : i==64 ? wchar_t(0x401) : wchar_t(0x451);
        WORD index=0xffff;
        pass=GetGlyphIndicesW(dc,&ch,1,&index,GGI_MARK_NONEXISTING_GLYPHS)!=GDI_ERROR && index && index!=0xffff;
        GLYPHMETRICS gm{}; MAT2 matrix{{0,1},{0,0},{0,0},{0,1}};
        DWORD bytes=pass ? GetGlyphOutlineW(dc,index,GGO_GRAY8_BITMAP|GGO_GLYPH_INDEX,&gm,0,nullptr,&matrix):GDI_ERROR;
        pass=pass && bytes!=GDI_ERROR && bytes && bytes<=65536;
        const int x=(24-int(gm.gmBlackBoxX))/2, y=baseline-gm.gmptGlyphOrigin.y;
        pass=pass && x>=0 && y>=0 && x+int(gm.gmBlackBoxX)<=24 && y+int(gm.gmBlackBoxY)<=24;
        if (!pass) { std::fprintf(stderr,"glyph U+%04x clips/absent: %d,%d + %lu,%lu\n",unsigned(ch),x,y,gm.gmBlackBoxX,gm.gmBlackBoxY); break; }
        std::vector<unsigned char> bitmap(bytes);
        pass=GetGlyphOutlineW(dc,index,GGO_GRAY8_BITMAP|GGO_GLYPH_INDEX,&gm,bytes,bitmap.data(),&matrix)!=GDI_ERROR;
        const unsigned stride=(gm.gmBlackBoxX+3)&~3u;
        pass=pass && stride*gm.gmBlackBoxY<=bytes;
        std::array<unsigned char,288> tile{};
        for (unsigned r=0;pass && r<gm.gmBlackBoxY;++r) for(unsigned c=0;c<gm.gmBlackBoxX;++c) {
            const auto v=bitmap[r*stride+c];
            if(v>64) { pass=false; break; }
            const unsigned px=unsigned(x)+c,py=unsigned(y)+r,n=(unsigned(v)*15+32)/64;
            tile[py*12+px/2]|=static_cast<unsigned char>(n<<((px%2)*4));
        }
        pass=pass && std::any_of(tile.begin(),tile.end(),[](auto b){return b!=0;});
        if (!pass) break;
        distinct.insert(tile); all.insert(all.end(),tile.begin(),tile.end());
        xmin=std::min(xmin,x);ymin=std::min(ymin,y);xmax=std::max(xmax,x+int(gm.gmBlackBoxX));ymax=std::max(ymax,y+int(gm.gmBlackBoxY));
        std::printf("%s{\"codepoint\":%u,\"bounds\":[%d,%d,%d,%d]}",i?",":"",unsigned(ch),x,y,x+int(gm.gmBlackBoxX),y+int(gm.gmBlackBoxY));
    }
    pass=pass && distinct.size()==66;
    if(pass) {
        FILE* output=_wfopen(argv[6],L"wb");
        pass=output && std::fwrite(all.data(),1,all.size(),output)==all.size();
        if(output) std::fclose(output);
    }
    std::printf("],\"russian_distinct_tiles\":%zu,\"ink_union\":[%d,%d,%d,%d],\"pass\":%s}\n",distinct.size(),xmin,ymin,xmax,ymax,pass?"true":"false");
    if(old && old!=HGDI_ERROR) SelectObject(dc,old);
    if(font) DeleteObject(font);
    if(dc) DeleteDC(dc);
    const bool removed=RemoveFontMemResourceEx(registration)!=0;
    return pass && removed ? 0:1;
}
