from pathlib import Path
import subprocess,tempfile,unittest,wave,struct
ROOT=Path(__file__).resolve().parents[1]
class PortableManifest(unittest.TestCase):
 def test_actual_reader_and_transaction(self):
  code=r'''
#include "native_lossless_music.cpp"
#include <cassert>
#include <sstream>
int main(int argc,char**argv){assert(argc==2);using namespace ps2::iop::native_music;
 for(const auto& valid:{std::string("Музыка 音楽.wav"),std::string("emoji \xf0\x9f\x8e\xb5.wav")})assert(manifest_utf8(valid));
 for(const auto& bad:{std::string("\xff"),std::string("\xc0\xaf"),std::string("\xed\xa0\x80"),std::string("\xf4\x90\x80\x80"),std::string("\xe2\x82"),std::string("x\0y",3)})assert(!manifest_utf8(bad));
 std::string line;std::size_t bytes=0;
 std::istringstream crlf(std::string(4096,'a')+"\r\nlast");
 assert(manifest_line(crlf,line,bytes)==ManifestLine::line&&line.size()==4096&&bytes==4098);
 assert(manifest_line(crlf,line,bytes)==ManifestLine::line&&line=="last");assert(manifest_line(crlf,line,bytes)==ManifestLine::end);
 std::istringstream huge(std::string(9000,'x'));bytes=0;
 assert(manifest_line(huge,line,bytes)==ManifestLine::row_limit&&line.size()<=4097&&bytes<=4098);
 std::istringstream growth("\n\n");bytes=1024*1024-1;
 assert(manifest_line(growth,line,bytes)==ManifestLine::line);assert(manifest_line(growth,line,bytes)==ManifestLine::total_limit);
 std::istringstream failed("x");failed.setstate(std::ios::badbit);bytes=0;
 assert(manifest_line(failed,line,bytes)==ManifestLine::read_error);
 const auto folder=std::filesystem::path(argv[1]),manifest=folder/"pack.txt";
 const auto write=[&](const std::string& value){std::ofstream f(manifest,std::ios::binary);f<<value;assert(f.good());};
 const std::string row="0 17 \"Музыка 音楽.wav\" - -";
 LosslessMusicCatalog catalog;std::string error;const TrackKey key{0,17};
 for(const auto& header:{std::string("AT1_LOSSLESS_MUSIC_V3\n"),std::string("\xef\xbb\xbf")+"AT1_LOSSLESS_MUSIC_V3\r\n"}){
  write(header+row+" - -\r\n");assert(catalog.load_manifest(manifest,&error));
 }
 std::array<std::int16_t,4> left{},right{};const auto revision=catalog.revision();
 for(const auto& content:{std::string("AT1_LOSSLESS_MUSIC_V3\n0 17 \"bad\xff.wav\" - - - -\n"),std::string("AT1_LOSSLESS_MUSIC_V3\n")+std::string(4097,'x'),std::string("AT1_LOSSLESS_MUSIC_V3\n")+row+" - -\n0 17 \"missing.wav\" - - - -"}){
  write(content);assert(!catalog.load_manifest(manifest,&error));assert(!error.empty());assert(catalog.revision()==revision);
  assert(catalog.replace(key,0,left,right)&&left[0]==1234&&right[0]==-1234);
 }
 write(std::string("\xef\xbb\xbf")+"AT1_LOSSLESS_MUSIC_V3\r\n"+row+" 1 5");
 assert(catalog.load_manifest(manifest,&error)&&catalog.describe(key)->frame_count==4);
}
'''
  with tempfile.TemporaryDirectory() as tmp:
   folder=Path(tmp);src=folder/'test.cpp';src.write_text(code);exe=folder/'test'
   with wave.open(str(folder/'Музыка 音楽.wav'),'wb') as f:
    f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(struct.pack('<hh',1234,-1234)*32)
   runtime=ROOT/'upstream/runtime/runtime'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-subobject-linkage','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(runtime/'include'),'-I'+str(runtime/'src/iop'),str(src),'-o',str(exe)],check=True,timeout=90)
   subprocess.run([str(exe),str(folder)],check=True,timeout=15)
if __name__=='__main__':unittest.main()
