"""Actual Gen destructor + make_shadow: allocation/retirement budget, fake GPU handles."""
from pathlib import Path
import subprocess,tempfile,unittest,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[1]
class Budget(unittest.TestCase):
 def test_retirement(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
  c='''#include <cstdint>
#include <memory>
#include <vector>
#include <cassert>
#include <cstdio>
using WGPUTexture=void*;using WGPUTextureView=void*;using WGPUBuffer=void*;using WGPUBindGroup=void*;
struct WGPUTextureDescriptor{int dimension=0;struct{unsigned width,height,depth;}size;unsigned mipLevelCount=0,sampleCount=0,format=0,usage=0;};
constexpr unsigned WGPUTextureDimension_2D=1,WGPUTextureFormat_RGBA8Unorm=1,WGPUTextureUsage_TextureBinding=1,WGPUTextureUsage_CopyDst=2;
#define WGPU_TEXTURE_DESCRIPTOR_INIT {}
bool fail_texture=false,fail_view=false;int token;
namespace memlog {void*new_texture(int,void*){return fail_texture?nullptr:&token;}void del_group(void*){}void del_buffer(void*){}void del_texture(void*){}}
void*wgpuTextureCreateView(void*,void*){return fail_view?nullptr:&token;}void wgpuTextureViewRelease(void*){}
struct {int device=0;} context;
struct {decltype(context)*ctx=&context;}g_gpu;
struct{std::uint64_t bytes=0;}LV;
std::uint64_t g_scene_shadow_bytes=0;
'''+scope(s,'struct Gen {')+';\n'+scope(s,'void make_shadow(')+'''
int main(){
 for(unsigned n=0;n<10;++n){std::vector<std::unique_ptr<Gen>>retired;
  for(unsigned i=0;i<3;++i){auto g=std::make_unique<Gen>();g->w=2560;g->h=1440;make_shadow(*g,true);make_shadow(*g,true);retired.push_back(std::move(g));}
  assert(g_scene_shadow_bytes==3ull*2560*1440*4);assert(LV.bytes==0);retired.clear();assert(g_scene_shadow_bytes==0);
 }
 {Gen g;g.w=100;g.h=80;fail_texture=true;make_shadow(g,true);assert(!g.shadow&&!g_scene_shadow_bytes);fail_texture=false;fail_view=true;make_shadow(g,true);assert(g.shadow&&!g.shadow_view&&g_scene_shadow_bytes==32000);fail_view=false;}
 assert(!g_scene_shadow_bytes);{Gen g;g.w=100;g.h=80;make_shadow(g);assert(LV.bytes==32000&&!g_scene_shadow_bytes);}assert(!g_scene_shadow_bytes);
 std::puts("PASS scene shadow reservation lifetime, resize/retirement and allocation failures");
}
'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(c);subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
