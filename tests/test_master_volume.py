from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]

class MasterVolume(unittest.TestCase):
 def test_pcm_menu_and_gain_contract(self):
  code=r'''
#include "stretch.hpp"
#include "at1_system_menu.hpp"
#include <algorithm>
#include <cassert>
#include <array>
#include <cmath>
static void signal(std::int16_t*out,std::size_t n){for(std::size_t i=0;i<n;++i){out[2*i]=24000;out[2*i+1]=-12000;}}
static void extreme(std::int16_t*out,std::size_t n){for(std::size_t i=0;i<n;++i){out[2*i]=32767;out[2*i+1]=-32768;}}
int main(){
 using namespace ps2sound;
 PipeConfig silent_config;silent_config.master_volume=0;SoundPipe silent(silent_config);
 std::array<std::int16_t,16> first{};silent.render(first.data(),8,0,extreme);
 for(auto value:first)assert(value==0);
 SoundPipe pipe;std::array<std::int16_t,1024> out{};
 pipe.render(out.data(),512,0,extreme);
 for(unsigned i=0;i<512;++i){assert(out[i*2]==32767);assert(out[i*2+1]==-32768);}
 pipe.request_volume(50);pipe.render(out.data(),512,.01,signal);
 assert(out[0]<24000 && out[0]>12000);
 for(unsigned i=240;i<512;++i){assert(out[i*2]==12000);assert(out[i*2+1]==-6000);}
 for(unsigned i=1;i<240;++i)assert(out[i*2]<=out[(i-1)*2]);
 pipe.request_muted(true);pipe.render(out.data(),512,.02,signal);
 for(unsigned i=240;i<512;++i)assert(out[i*2]==0&&out[i*2+1]==0);
 pipe.request_muted(false);pipe.render(out.data(),512,.03,signal);
 assert(out[1022]==12000&&out[1023]==-6000);
 pipe.request_volume(0);pipe.render(out.data(),512,.04,extreme);
 assert(out[1022]==0&&out[1023]==0);
 pipe.request_volume(100);pipe.render(out.data(),512,.05,extreme);
 assert(out[1022]==32767&&out[1023]==-32768);
 pipe.request_volume(-1);assert(pipe.volume_requested()==0);
 pipe.request_volume(101);assert(pipe.volume_requested()==100);
 // Launch trim affects callback PCM from the first block, not the producer,
 // its timing or the pre-gain diagnostic dump.
 PipeConfig config;config.stretch=false;
 SoundPipe a(config);config.master_volume=25;SoundPipe b(config);
 b.device_tap.on=true;b.heard_tap.on=true;
 std::array<std::int16_t,960> pcm{},left{},right{};
 for(unsigned i=0;i<480;++i){pcm[2*i]=16000;pcm[2*i+1]=-8000;}
 for(int block=0;block<30;++block){
   const double t=block*.01;
   a.push(pcm.data(),480,t);b.push(pcm.data(),480,t);
   a.frame(t);b.frame(t);
   a.render(left.data(),480,t);b.render(right.data(),480,t);
   assert(left==pcm);
   for(unsigned i=0;i<480;++i){assert(right[2*i]==4000);assert(right[2*i+1]==-2000);}
   std::vector<std::int16_t> pre_gain,callback;
   b.device_tap.take(pre_gain);b.heard_tap.take(callback);
   assert(std::ranges::equal(pre_gain,pcm)&&std::ranges::equal(callback,right));
   assert(a.queued_ms()==b.queued_ms()&&a.tempo()==b.tempo());
   assert(a.stats().played==b.stats().played&&a.stats().silence==b.stats().silence);
 }
 namespace menu=ps2::at1_system_menu;
 menu::HostView view;view.audio=true;
 auto page=at1::pc_settings::build(view,0);
 assert(page.rows[0]=="> Basic settings");
 for(const auto &row:page.rows)assert(row.find("volume")==std::string::npos);
 assert(page.rows[4]=="  More audio settings");
 assert(menu::row_commands(false,true)[0]==menu::Command::basic);
 assert(!menu::adjustment_command(menu::row_commands(false,true)[0]));
 assert(menu::row_commands(false,true)[4]==menu::Command::audio_levels);
 assert(menu::navigation_command(menu::Command::audio_levels));
 view.soundtrack_available=true;
 assert(menu::row_commands(false,true,false,true,false,false,false,true)[1]==menu::Command::soundtrack);
 view.audio_levels=true;
 for(const auto &row:at1::pc_settings::build(view,0).rows)assert(row.find("volume")==std::string::npos);
}
'''
  with tempfile.TemporaryDirectory() as d:
   d=Path(d);src=d/'test.cpp';src.write_text(code);exe=d/'test'
   subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),str(src),str(ROOT/'upstream/runtime/host/stretch.cpp'),'-pthread','-o',str(exe)],check=True)
   subprocess.run([str(exe)],check=True)
 def test_mirrors_and_final_consumer(self):
  for native,mirror in [('native/at1_player_settings.hpp','upstream/runtime/host/at1_player_settings.hpp'),('native/at1_system_menu.hpp','upstream/runtime/runtime/include/at1_system_menu.hpp'),('native/at1_pc_settings_model.hpp','upstream/runtime/runtime/include/at1_pc_settings_model.hpp')]:
   self.assertEqual((ROOT/native).read_bytes(),(ROOT/mirror).read_bytes())
  self.assertFalse((ROOT/'upstream/runtime/runtime/src/at1_system_menu.cpp').exists())
  launcher=(ROOT/'native/port_launcher.cpp').read_text()
  self.assertIn('{L"--master-volume", L"master_volume"}',launcher)
  self.assertIn('at1_player_settings::audio_environment(settings)',launcher)
  window=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  self.assertIn('config.master_volume=',window)
  self.assertNotIn('Command::master_volume',window)
  self.assertNotIn('g_pipe->request_volume(target.master_volume)',window)
if __name__=='__main__':unittest.main()
