"""Exact private-GDI raster regression/benchmark; never launches a game/window.

WINDOWS_CXX selects the installed native Windows compiler for a WSL run.
The frozen pre-session rasterizer below is the pixel and metrics reference.
Both lanes run real GDI against the same supplied TTF, not a mocked rasterizer.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WCXX = os.environ.get('WINDOWS_CXX')


def command(args, **kwargs):
    r = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=300, **kwargs)
    if r.returncode:
        raise AssertionError(f'exit={r.returncode} {args}\n{r.stdout}\n{r.stderr}')
    return r


def winpath(p):
    return command(['wslpath', '-w', str(Path(p).resolve())]).stdout.strip()


LEGACY_RASTER = r"""static bool rasterize_glyph(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics,int pen_inset) {
    out.fill(0);error.clear();if(russian_index(c)<0 && !(c>=0x20&&c<=0x7e)){error="not a Russian/printable ASCII glyph";return false;}
#ifdef _WIN32
    if(font.weight<100||font.weight>900||font.em<1||font.em>24||font.baseline<0||font.baseline>24||font.face.empty()||font.face.find('\0')!=std::string::npos||(font.registration!=FontRegistration::memory_private&&font.registration!=FontRegistration::file_private)) {error="invalid exact font metrics";return false;}
    auto wide=[](const std::string &s){int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);std::wstring out(n,L'\0');if(n)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),out.data(),n);return out;};
    auto face_name=wide(font.face); if(face_name.empty()||face_name.size()>=LF_FACESIZE){error="font UTF8/face bound";return false;}
    struct PrivateFont {
        std::wstring file; Bytes bytes; HANDLE memory{};
        ~PrivateFont(){if(memory)RemoveFontMemResourceEx(memory);if(!file.empty())RemoveFontResourceExW(file.c_str(),FR_PRIVATE,nullptr);}
    } registration;
    if(!font.file.empty()) {
        if(!std::filesystem::is_regular_file(font.file)||font.file.extension()!=L".ttf"){error="private bundled TTF required";return false;}
        if(font.registration==FontRegistration::file_private) {
            registration.file=font.file.wstring();
            if(AddFontResourceExW(registration.file.c_str(),FR_PRIVATE,nullptr)<=0){registration.file.clear();error="AddFontResourceExW FR_PRIVATE failed (UNC paths may be unsupported)";return false;}
        }else{
            // Memory fonts are inherently process-private and work on WSL UNC.
            // Retain the bundled bytes/handle until every selected HFONT is gone.
            registration.bytes=read_file(font.file,16u<<20);DWORD count=0;
            registration.memory=AddFontMemResourceEx(registration.bytes.data(),DWORD(registration.bytes.size()),nullptr,&count);
            if(!registration.memory||!count){error="AddFontMemResourceEx private registration failed";return false;}
        }
    }
    struct Gdi {
        HDC dc=CreateCompatibleDC(nullptr);HFONT font{};HGDIOBJ old{};
        ~Gdi(){if(dc && old && old!=HGDI_ERROR)SelectObject(dc,old);if(font)DeleteObject(font);if(dc)DeleteDC(dc);}
    } g;
    if(!g.dc){error="CreateCompatibleDC failed";return false;}
    g.font=CreateFontW(-font.em,0,0,0,font.weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,face_name.c_str());
    if(!g.font){error="CreateFontW exact face failed";return false;}
    g.old=SelectObject(g.dc,g.font);if(!g.old || g.old==HGDI_ERROR){error="SelectObject failed";return false;}
    wchar_t face[64]{};if(!GetTextFaceW(g.dc,64,face)||lstrcmpW(face,face_name.c_str())!=0){error="exact font face substitution refused";return false;}
    wchar_t ch=wchar_t(c);WORD glyph=0xffff;
    if(GetGlyphIndicesW(g.dc,&ch,1,&glyph,GGI_MARK_NONEXISTING_GLYPHS)==GDI_ERROR || glyph==0xffff || glyph==0){error="missing actual private font glyph";return false;}
    MAT2 matrix{{0,1},{0,0},{0,0},{0,1}};GLYPHMETRICS gm{};TEXTMETRICW tm{};
    if(!GetTextMetricsW(g.dc,&tm)){error="GetTextMetricsW failed";return false;}
    if(!font.file.empty()) {
        auto supplied=read_file(font.file,16u<<20);auto n=GetFontData(g.dc,0,0,nullptr,0);
        // Reject GDI synthetic weight: bind OS/2.usWeightClass in this static TTF.
        auto be16=[&](std::size_t p)->unsigned {require(p<=supplied.size()&&supplied.size()-p>=2,"TTF field bound");return unsigned(supplied[p])*256+supplied[p+1];};
        auto be32=[&](std::size_t p)->std::uint32_t {return (std::uint32_t(be16(p))<<16)|be16(p+2);};
        bool actual_weight=false;auto tables=be16(4);
        for(unsigned i=0;i<tables;++i){std::size_t p=12+std::size_t(i)*16;
            if(be32(p)==0x4f532f32){auto at=be32(p+8),size=be32(p+12);require(at<=supplied.size()&&size<=supplied.size()-at&&size>=6,"OS/2 table bound");actual_weight=int(be16(at+4))==font.weight;}}
        if(!actual_weight){error="exact intrinsic TTF weight mismatch (synthetic weight refused)";return false;}
        if(n==GDI_ERROR||n!=supplied.size()){error="selected font is not the bundled TTF";return false;}
        Bytes actual(n);if(GetFontData(g.dc,0,0,actual.data(),n)!=n||actual!=supplied){error="selected private font data drift/substitution";return false;}
    }
    if(tm.tmWeight!=font.weight || tm.tmHeight-tm.tmInternalLeading!=font.em){error="exact font weight/em mismatch";return false;}
    if(c==U' ') {
        if(GetGlyphOutlineW(g.dc,glyph,GGO_METRICS|GGO_GLYPH_INDEX,&gm,0,nullptr,&matrix)==GDI_ERROR||gm.gmCellIncX<=0||gm.gmCellIncX>24){error="blank advance bound";return false;}
        if(metrics)*metrics={int(gm.gmCellIncX),0};return true;
    }
    const UINT flags=GGO_GRAY8_BITMAP|GGO_GLYPH_INDEX;
    auto bytes=GetGlyphOutlineW(g.dc,glyph,flags,&gm,0,nullptr,&matrix);
    if(bytes==GDI_ERROR || bytes==0 || bytes>65536){error="unavailable glyph outline";return false;}
    const int x=font.proportional?int(gm.gmptGlyphOrigin.x)+pen_inset:(24-int(gm.gmBlackBoxX))/2,y=font.baseline-gm.gmptGlyphOrigin.y;
    if(gm.gmCellIncX<=0||gm.gmCellIncX>24){error="glyph advance bound";return false;}
    if(metrics)*metrics={int(gm.gmCellIncX),int(gm.gmptGlyphOrigin.x)+int(gm.gmBlackBoxX)+(font.proportional?pen_inset:0)};
    if(x<0 || y<0 || x+gm.gmBlackBoxX>24 || y+gm.gmBlackBoxY>24){error="glyph would crop outside 24x24: "+std::to_string(x)+","+std::to_string(y)+" + "+std::to_string(gm.gmBlackBoxX)+","+std::to_string(gm.gmBlackBoxY);return false;}
    Bytes bitmap(bytes);if(GetGlyphOutlineW(g.dc,glyph,flags,&gm,bytes,bitmap.data(),&matrix)==GDI_ERROR){error="glyph outline read failed";return false;}
    auto stride=(gm.gmBlackBoxX+3)&~3u;
    if(std::uint64_t(stride)*gm.gmBlackBoxY>bytes){error="glyph bitmap stride bound";return false;}
    for(unsigned row=0;row<gm.gmBlackBoxY;++row)for(unsigned col=0;col<gm.gmBlackBoxX;++col){auto v=bitmap[row*stride+col];if(v>64){error="GDI gray level bound";out.fill(0);return false;}
        unsigned px=unsigned(x)+col,py=unsigned(y)+row,n=(unsigned(v)*15+32)/64;out[py*12+px/2]|=std::uint8_t(n<<((px%2)*4));}
    if(std::all_of(out.begin(),out.end(),[](auto b){return b==0;})){error="empty actual glyph";return false;}return true;
#else
    (void)font;(void)metrics;(void)pen_inset;error="actual Windows GDI required";return false;
#endif
}"""

LINUX_PROBE = r"""
#include "at1_font_raster.hpp"
#include <cassert>
#include <iostream>
int main(){using namespace ps2::at1_text;
    Tile tile;std::string error;NativeGlyphMetrics metric{97,98};NativeFontConfig font;
    for(char32_t c:{char32_t(0),char32_t(31),char32_t(127),char32_t(0x3000),char32_t(0xe000),char32_t(0xff1f),char32_t(0x1f600)}){
        tile.fill(255);assert(!font_backend::rasterize(c,font,tile,error,&metric,1));
        assert(error=="not an owned Russian/ASCII/punctuation glyph");for(auto b:tile)assert(!b);
    }
    for(char32_t c:{U'А',U'я',U'Ё',U'ё',U' ',U'~',U'…',U'№'}){
        tile.fill(255);assert(!font_backend::rasterize(c,font,tile,error,&metric,0));
        assert(error=="actual Windows GDI required");for(auto b:tile)assert(!b);
        assert(metric.advance==97&&metric.ink_right==98);
    }
    std::cout<<"Linux scalar/fail-closed/output/metrics PASS\n";
}
"""

WINDOWS_PROBE = r"""
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "at1_font_raster.hpp"
#include <algorithm>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace ps2::at1_text;
namespace baseline {
using Bytes=std::vector<std::uint8_t>;
void require(bool yes,const char *error){if(!yes)throw std::runtime_error(error);}
int russian_index(char32_t c){return c>=0x410&&c<=0x44f?int(c-0x410):c==0x401?64:c==0x451?65:-1;}
Bytes read_file(const std::filesystem::path &p,std::size_t bound){
    std::ifstream f(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open package/ELF");auto n=f.tellg();
    require(n>=0&&std::uint64_t(n)<=bound,"package/ELF size bound");Bytes bytes(std::size_t(n),0);f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()),n);require(bool(f),"truncated package/ELF");return bytes;
}
@LEGACY@
}
void check(bool yes,const char *error){if(!yes)throw std::runtime_error(error);}
using Raster=bool(*)(char32_t,const NativeFontConfig&,Tile&,std::string&,NativeGlyphMetrics*,int);
void compare(char32_t c,const NativeFontConfig &font,int inset){
    Tile a,b;std::string x,y;NativeGlyphMetrics m{71,72},n=m;
    const auto old_ok=baseline::rasterize_glyph(c,font,a,x,&m,inset);
    const auto new_ok=font_backend::rasterize(c,font,b,y,&n,inset);
    if(old_ok!=new_ok||a!=b||m.advance!=n.advance||m.ink_right!=n.ink_right){
        std::cerr<<"compare scalar="<<unsigned(c)<<" inset="<<inset<<" old="<<old_ok<<":"<<x<<" new="<<new_ok<<":"<<y<<"\n";
        throw std::runtime_error("baseline/session result, pixels or metrics differ");
    }
}
NativeFontConfig config(const char *path){return {std::filesystem::u8path(path),"Rounded Mplus 1c Medium",500,20,19,FontRegistration::memory_private,true};}
int main(int argc,char **argv){try{
    check(argc>=3,"MODE TTF [TILES]");const std::string mode=argv[1];auto font=config(argv[2]);
    if(mode=="new"||mode=="old"){
        check(argc==4,"MODE TTF TILES");std::ofstream output(std::filesystem::u8path(argv[3]),std::ios::binary);
        auto raster=mode=="new"?font_backend::rasterize:baseline::rasterize_glyph;
        std::vector<Tile> russian;const auto begin=std::chrono::steady_clock::now();
        for(int i=0;i<161;++i){const auto c=i<64?char32_t(0x410+i):i==64?U'Ё':i==65?U'ё':char32_t(32+i-66);
            Tile tile;NativeGlyphMetrics metric;std::string why;check(raster(c,font,tile,why,&metric,1),why.c_str());
            if(i<66){for(const auto &old:russian)check(old!=tile,"duplicate Russian tile");russian.push_back(tile);}
            check(metric.advance>0&&metric.advance<=24&&metric.ink_right>=0&&metric.ink_right<=24,"metric bounds");
            check(std::any_of(tile.begin(),tile.end(),[](auto b){return b!=0;})==(c!=U' '),"blank glyph identity");
            output.write(reinterpret_cast<const char*>(tile.data()),tile.size());
            const std::int32_t pair[]={metric.advance,metric.ink_right};output.write(reinterpret_cast<const char*>(pair),sizeof pair);
        }
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count();
        std::cout<<"{\"lane\":\""<<mode<<"\",\"glyphs\":161,\"microseconds\":"<<us<<"}\n";
    }else if(mode=="contracts"){
        // Legacy pen=0, both fixed/proportional, every Russian letter; all ASCII
        // in fixed mode, and the intentionally cropped j in proportional pen=0.
        for(bool proportional:{false,true}){
            font.proportional=proportional;
            for(int i=0;i<66;++i)compare(i<64?char32_t(0x410+i):i==64?U'Ё':U'ё',font,0);
            for(char32_t c=32;c<=126;++c)compare(c,font,proportional?1:0);
        }
        compare(U'j',font,0);compare(U' ',font,0);compare(U'ё',font,1);
        for(char32_t c:{char32_t(0),char32_t(31),char32_t(127),char32_t(0xe000),char32_t(0xff1f),char32_t(0x1f600)})compare(c,font,1);
        auto bad=font;bad.face="M PLUS Rounded 1c";compare(U'А',bad,1);
        bad=font;bad.weight=400;compare(U'А',bad,1);bad=font;bad.em=22;compare(U'Д',bad,1);
        bad=font;bad.baseline=0;compare(U'А',bad,1);bad=font;bad.baseline=24;compare(U'Д',bad,1);
        bad=font;bad.face="\xff";compare(U'А',bad,1);bad.face=std::string("bad\0face",8);compare(U'А',bad,1);
        bad=font;bad.registration=FontRegistration(19);compare(U'А',bad,1);
        bad=font;bad.file += L".missing.ttf";compare(U'А',bad,1);
        bad=font;bad.baseline=18;compare(U'А',bad,1);compare(U'А',font,1);
        bad=font;bad.registration=FontRegistration::file_private;
        // UNC file-private may be unsupported by GDI; preserve the exact refusal.
        compare(U'А',bad,1);compare(U'А',font,1);
        std::cout<<"pixel/metrics/66 identity/fixed/proportional/pen0+1/space/crop/missing/face/weight/em/baseline/file-private PASS\n";
    }else if(mode=="cold"){
        const std::array chars{U'А',U'Ё',U'ё',U'A',U'j',U' '};
        std::array<Tile,chars.size()> pixels;
        std::array<NativeGlyphMetrics,chars.size()> metrics;
        std::string why;
        for(std::size_t i=0;i<chars.size();++i)
            check(baseline::rasterize_glyph(chars[i],font,pixels[i],why,&metrics[i],1),why.c_str());
        font_backend::ColdRasterScope scope;
        for(int pass=0;pass<3;++pass)for(std::size_t i=0;i<chars.size();++i){
            Tile tile;NativeGlyphMetrics metric;
            check(font_backend::rasterize(chars[i],font,tile,why,&metric,1),why.c_str());
            check(tile==pixels[i]&&metric.advance==metrics[i].advance&&metric.ink_right==metrics[i].ink_right,"cold raster changed pixels/metrics");
        }
        check(scope.finish(why),why.c_str());
        std::cout<<"cold raster: exact pixels and metrics PASS\n";
    }else if(mode=="labels"){
        const std::array chars{U' ',U'　',U'A',U'j',U'Ё',U'ё',U'…',U'新',U'名',U'？'};
        std::string why;
        font_backend::LabelTile tile;
        NativeGlyphMetrics metric;
        check(!font_backend::rasterize_label(U'A',tile,why,metric),"unprepared label accepted");
        check(font_backend::prepare_label(font,why),why.c_str());
        for(auto c:chars){
            check(font_backend::rasterize_label(c,tile,why,metric),why.c_str());
            const bool visible=std::any_of(tile.begin(),tile.end(),[](auto pixel){return pixel!=0;});
            check(visible==(c!=U' ' && c!=U'　') && metric.advance>0,"incorrect label ink or advance");
            font_backend::LabelTile repeated;
            NativeGlyphMetrics repeated_metric;
            check(font_backend::rasterize_label(c,repeated,why,repeated_metric),why.c_str());
            check(tile==repeated && metric.advance==repeated_metric.advance &&
                  metric.ink_right==repeated_metric.ink_right,"changing label pixels or metrics");
        }
        bool foreign=false;
        std::thread other([&]{std::string e;font_backend::LabelTile t;NativeGlyphMetrics m;foreign=font_backend::rasterize_label(U'A',t,e,m);});
        other.join();
        check(!foreign,"another thread used an unprepared label face");
        auto missing=font;missing.file+=L".missing.ttf";
        check(!font_backend::prepare_label(missing,why),"missing rebind was accepted");
        check(!font_backend::rasterize_label(U'A',tile,why,metric),"failed rebind retained stale face");
        std::cout<<"dense labels: stable pixels and metrics PASS\n";
    }else if(mode=="lifecycle"){
        Tile tile;NativeGlyphMetrics metric;std::string why;
        check(font_backend::rasterize(U'А',font,tile,why,&metric,1),why.c_str());
        check(font_backend::rasterize(U'ё',font,tile,why,&metric,0),why.c_str());
        auto file=font;file.registration=FontRegistration::file_private;
        const bool file_ok=font_backend::rasterize(U'А',file,tile,why,&metric,1);
        const auto file_error=why;
        if(file_ok){
            check(font_backend::rasterize(U'ё',file,tile,why,&metric,0),why.c_str());
        }else check(file_error=="AddFontResourceExW FR_PRIVATE failed (UNC paths may be unsupported)",file_error.c_str());
        check(font_backend::rasterize(U'А',font,tile,why,&metric,1),why.c_str());
        auto absent=font;absent.file+=L".missing.ttf";
        check(!font_backend::rasterize(U'А',absent,tile,why,&metric,1),"missing source did not expire cache");
        std::cout<<"file_private="<<(file_ok?"actual-success":file_error)<<"; session cleanup PASS\n";
    }else if(mode=="invalidate"){
        Tile tile;NativeGlyphMetrics metric;std::string why;
        check(font_backend::rasterize(U'А',font,tile,why,&metric,1),why.c_str());
        const auto writer=CreateFileW(font.file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        check(writer==INVALID_HANDLE_VALUE&&GetLastError()==ERROR_SHARING_VIOLATION,"registered source was not pinned against Windows writes");
        std::cout<<"READY\n"<<std::flush;std::string line;std::getline(std::cin,line);
        // Python replaces the same path through WSL with a same-size TTF whose
        // intrinsic OS/2 weight changed, then restores mtime. ChangeTime/file ID
        // must invalidate instead of returning the already-cached valid glyph.
        check(!font_backend::rasterize(U'А',font,tile,why,&metric,1),"same-path replacement reused stale font");
        check(why.find("weight mismatch")!=std::string::npos||why.find("data drift")!=std::string::npos||why.find("not the bundled TTF")!=std::string::npos||why.find("private TTF changed")!=std::string::npos,why.c_str());
        std::cout<<"REJECTED "<<why<<"\n"<<std::flush;std::getline(std::cin,line);
        check(font_backend::rasterize(U'А',font,tile,why,&metric,1),why.c_str());
        std::cout<<"same-path same-size restored-mtime replacement rejected + restored font recovered PASS\n";
    }else throw std::runtime_error("unknown mode");
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
"""


class FontRasterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if destination := os.environ.get('AGENT_OUT_DIR'):
            cls.out = Path(destination) / 'font-raster'
            cls.out.mkdir(exist_ok=True)
        else:
            tmp = tempfile.TemporaryDirectory(prefix='font-raster-')
            cls.addClassCleanup(tmp.cleanup)
            cls.out = Path(tmp.name)
        cls.font = PROJECT / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
        cls.includes = ['-I'+str(RUNTIME/'runtime/include'), '-I'+str(PROJECT/'native')]

    def test_linux_fail_closed(self):
        cpp, exe = self.out/'linux.cpp', self.out/'linux'
        cpp.write_text(LINUX_PROBE)
        command(['g++', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', *self.includes,
                 cpp, PROJECT/'native/at1_font_raster.cpp', '-o', exe])
        self.assertIn('PASS', command([exe]).stdout)

    @unittest.skipUnless(WCXX, 'WINDOWS_CXX required for actual no-window Windows GDI')
    def test_windows_exact_session_and_benchmark(self):
        cpp, exe = self.out/'windows.cpp', self.out/'font-raster.exe'
        cpp.write_text(WINDOWS_PROBE.replace('@LEGACY@', LEGACY_RASTER))
        env = dict(os.environ)
        env['TEMP'] = env['TMP'] = winpath(self.out)
        env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV',''), 'TEMP', 'TMP']))
        command([WCXX, '-std=c++20', '-O2', '-g0', '-static', '-Wall', '-Wextra',
                 '-I'+winpath(RUNTIME/'runtime/include'), '-I'+winpath(PROJECT/'native'),
                 winpath(cpp), winpath(PROJECT/'native/at1_font_raster.cpp'), '-lgdi32', '-o', winpath(exe)], env=env)
        exe.chmod(0o700)
        records=[]
        # Optimized lane goes first, so its timing includes cold GDI/private
        # registration rather than borrowing the baseline's warmed font cache.
        for lane in ('new', 'old'):
            tiles=self.out/(lane+'.tiles-metrics')
            result=command([exe, lane, winpath(self.font), winpath(tiles)], env=env)
            records.append(json.loads(result.stdout))
        a,b=(self.out/'new.tiles-metrics').read_bytes(),(self.out/'old.tiles-metrics').read_bytes()
        self.assertEqual(len(a), 161*(288+8))
        self.assertEqual(a,b, '161 exact tile pixels + advance/ink_right pairs changed')
        new,old=records
        result=command([exe, 'contracts', winpath(self.font)], env=env)
        self.assertIn('file-private PASS',result.stdout)
        self.assertIn('exact pixels and metrics PASS', command([exe, 'cold', winpath(self.font)], env=env).stdout)
        self.assertIn('stable pixels and metrics PASS', command([exe, 'labels', winpath(self.font)], env=env).stdout)
        # Invalidation uses only a disposable copied font, never the bundled TTF.
        copied=self.out/'mutable.ttf'
        shutil.copyfile(self.font,copied)
        data=bytearray(copied.read_bytes())
        for i in range(struct.unpack_from('>H',data,4)[0]):
            table=12+i*16
            if data[table:table+4]==b'OS/2':
                offset=struct.unpack_from('>I',data,table+8)[0]
                struct.pack_into('>H',data,offset+4,400)
                break
        else:
            self.fail('fixture has no OS/2 table')
        lifecycle=command([exe, 'lifecycle', winpath(self.font)], env=env).stdout.strip()
        self.assertIn('session cleanup PASS',lifecycle)
        invalidations=[]
        for mutation in ('replace','overwrite'):
            copied=self.out/('mutable-'+mutation+'.ttf')
            copied.write_bytes(self.font.read_bytes())
            stamp=copied.stat()
            replacement=self.out/'replacement.ttf'
            replacement.write_bytes(data)
            os.utime(replacement,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
            child=subprocess.Popen([str(exe),'invalidate',winpath(copied)], env=env,
                                   text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
            try:
                self.assertEqual(child.stdout.readline().strip(),'READY')
                if mutation=='replace':
                    os.replace(replacement,copied)
                else:
                    copied.write_bytes(data)
                    os.utime(copied,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
                    self.assertEqual(copied.stat().st_ino,stamp.st_ino,'in-place fixture changed identity')
                self.assertEqual(copied.stat().st_size,stamp.st_size)
                self.assertEqual(copied.stat().st_mtime_ns,stamp.st_mtime_ns)
                child.stdin.write('changed\n');child.stdin.flush()
                rejection=child.stdout.readline().strip()
                if not rejection.startswith('REJECTED '):
                    stdout,stderr=child.communicate(timeout=10)
                    self.fail(f'{mutation}: {rejection}\n{stdout}\n{stderr}')
                replacement.write_bytes(self.font.read_bytes())
                os.replace(replacement,copied)
                stdout,stderr=child.communicate('restored\n',timeout=60)
                self.assertEqual(child.returncode,0,stdout+'\n'+stderr)
                self.assertIn('restored font recovered PASS',stdout)
                invalidations.append({'mutation':mutation,'result':rejection})
            finally:
                if child.poll() is None:
                    child.kill();child.communicate(timeout=15)
        report={'scope':'actual no-window GDI startup font batch, not end-to-end game startup',
                'glyphs':161,'pixels_and_metrics_equal':True,
                'tiles_metrics_sha256':hashlib.sha256(a).hexdigest(),
                'font_sha256':hashlib.sha256(self.font.read_bytes()).hexdigest(),
                'lanes':records,'batch_speedup':old['microseconds']/max(new['microseconds'],1),
                'batch_saved_seconds':(old['microseconds']-new['microseconds'])/1_000_000,
                'contracts':result.stdout.strip(),'invalidation':invalidations,'lifecycle':lifecycle,
                'source_sha256':{name:hashlib.sha256((PROJECT/name).read_bytes()).hexdigest() for name in
                    ('native/at1_font_raster.hpp','native/at1_font_raster.cpp','tests/test_native_font_raster.py')}}
        (self.out/'receipt.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
        print(json.dumps(report,ensure_ascii=False))


if __name__=='__main__':
    unittest.main(verbosity=2)
