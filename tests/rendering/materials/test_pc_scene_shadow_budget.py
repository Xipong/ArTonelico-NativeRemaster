"""Check production color shadow and shared depth retirement with inert GPU handles."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import subprocess,tempfile,unittest,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[3]
class Budget(unittest.TestCase):
 def test_retirement(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
  c='''#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <cassert>
#include <cstdio>
using WGPUTexture=void*;using WGPUTextureView=void*;using WGPUBuffer=void*;using WGPUBindGroup=void*;
struct WGPUTextureDescriptor{int dimension=0;struct{unsigned width,height,depth;}size;unsigned mipLevelCount=0,sampleCount=0,format=0,usage=0;};
constexpr unsigned WGPUTextureDimension_2D=1,WGPUTextureFormat_RGBA8Unorm=1,WGPUTextureUsage_TextureBinding=1,WGPUTextureUsage_CopyDst=2;
#define WGPU_TEXTURE_DESCRIPTOR_INIT {}
bool fail_texture=false,fail_view=false;int token,depth_texture,depth_view;
unsigned depth_textures_released=0,depth_views_released=0;
namespace memlog {
void*new_texture(int,void*){return fail_texture?nullptr:&token;}
void del_group(void*){}
void del_buffer(void*){}
void del_texture(void *v){if(v==&depth_texture)++depth_textures_released;}
}
void*wgpuTextureCreateView(void*,void*){return fail_view?nullptr:&token;}
void wgpuTextureViewRelease(void *v){if(v==&depth_view)++depth_views_released;}
struct {int device=0;} context;
struct {decltype(context)*ctx=&context;}g_gpu;
std::uint64_t g_scene_shadow_bytes=0;
namespace native_memory { struct Coverage; struct Layout {}; }
namespace at1::camera { constexpr float classic_x_scale = 1.f; }
namespace at1::effect_author { struct Group {}; }
namespace at1::wgpu_scene { struct AuthoredPart {}; }
struct MotionDepthClaim;
struct OrderedSceneFrame {};
'''+scope(s,'struct MotionPrefixStamp {')+';\n'+scope(s,'struct SceneDepth {')+';\n'+scope(s,'struct Gen {')+';\n'+scope(s,'void make_shadow(')+'''
int main(){
 for(unsigned n=0;n<10;++n){std::vector<std::unique_ptr<Gen>>retired;
  for(unsigned i=0;i<3;++i){auto g=std::make_unique<Gen>();g->w=2560;g->h=1440;make_shadow(*g);make_shadow(*g);retired.push_back(std::move(g));}
  assert(g_scene_shadow_bytes==3ull*2560*1440*4);retired.clear();assert(g_scene_shadow_bytes==0);
 }
 {Gen g;g.w=100;g.h=80;fail_texture=true;make_shadow(g);assert(!g.shadow&&!g_scene_shadow_bytes);fail_texture=false;fail_view=true;make_shadow(g);assert(g.shadow&&!g.shadow_view&&g_scene_shadow_bytes==32000);fail_view=false;}
 assert(!g_scene_shadow_bytes);{Gen g;g.w=100;g.h=80;make_shadow(g);assert(g_scene_shadow_bytes==32000);}assert(!g_scene_shadow_bytes);
 // Two color generations can reference the same working depth. Retiring
 // either color's private shadow must not release shared depth prematurely.
 {
  auto a=std::make_unique<Gen>();
  auto b=std::make_unique<Gen>();
  a->w=b->w=100;a->h=b->h=80;
  a->depth_owner=std::make_shared<SceneDepth>();
  a->depth_owner->texture=&depth_texture;a->depth_owner->view=&depth_view;
  b->depth_owner=a->depth_owner;
  a->depth=b->depth=&depth_texture;a->depth_view=b->depth_view=&depth_view;
  make_shadow(*a);make_shadow(*b);
  assert(g_scene_shadow_bytes==64000);
  a.reset();
  assert(g_scene_shadow_bytes==32000 && !depth_textures_released && !depth_views_released);
  b.reset();
  assert(!g_scene_shadow_bytes && depth_textures_released==1 && depth_views_released==1);
 }
 std::puts("PASS color shadow budget and shared depth retirement");
}
'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(c);subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
