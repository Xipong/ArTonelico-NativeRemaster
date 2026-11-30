from pathlib import Path
import os
import json
import subprocess
ROOT=Path(__file__).resolve().parents[1]


def test_scene_gpu_provenance(tmp_path):
    binary=tmp_path/'gpu-provenance'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/scene_gpu_provenance_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary),str(tmp_path/"report.json")],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

    data=json.loads((tmp_path/'report.json').read_text())['dma_provenance']['gpu_commands']
    assert len(data)==2 and data[1]['shape_word']==28
    assert data[0]['groups']==[4,1] and data[0]['queue_completion_proven']
    assert len(data[0]['shape'])==28 and len(data[0]['setup'])==40 and len(data[0]['params'])==64


def test_production_queue_completion(tmp_path):
    # Completion now belongs to the exact submitted HSE serial, not to an
    # isolated-replay fence. Execute the actual callback with controlled queue
    # statuses, including failures and out-of-order completions.
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    function=source[source.index('void hse_submitted(std::uint64_t serial) {'):source.index('\nnamespace post {',source.index('void hse_submitted(std::uint64_t serial) {'))]
    stub=r'''
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <map>
#include <vector>
using WGPUQueueWorkDoneStatus=int; using WGPUStringView=int;
constexpr int WGPUQueueWorkDoneStatus_Success=1,WGPUCallbackMode_AllowProcessEvents=2;
struct WGPUQueueWorkDoneCallbackInfo {int mode{};void (*callback)(int,int,void*,void*){};void *userdata1{};};
#define WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT {}
int g_queue=1;
namespace hse {
enum class RasterStage {prepared,submitted,completed,failed,unobserved};
std::map<std::uint64_t,RasterStage> stages;
bool raster_submit_status(std::uint64_t serial,RasterStage from,RasterStage to) {
 auto pos=stages.find(serial);
 if (pos==stages.end() || pos->second!=from) return false;
 pos->second=to;
 return true;
}
}
std::vector<WGPUQueueWorkDoneCallbackInfo> pending;
void wgpuQueueOnSubmittedWorkDone(int q,WGPUQueueWorkDoneCallbackInfo c){
 assert(q==1 && c.callback && c.userdata1);
 pending.push_back(c);
}
void finish(unsigned i,int status) {
 auto c=pending.at(i);pending.at(i)={};
 assert(c.callback);c.callback(status,0,c.userdata1,nullptr);
}
'''
    text=stub+function+r'''
int main(){
 using Stage=hse::RasterStage;
 using hse::stages;
 hse_submitted(0);hse_submitted(999);assert(pending.empty());
 for(int code=0;code<5;++code){
  const auto serial=std::uint64_t(code+1);
  stages[serial]=Stage::prepared;
  hse_submitted(serial);
  assert(stages.at(serial)==Stage::submitted && pending.size()==1);
  hse_submitted(serial);assert(pending.size()==1); // no duplicate observer
  finish(0,code);pending.clear();
  assert(stages.at(serial)==(code==1?Stage::completed:Stage::failed));
 }
 // Each callback belongs to its submission, regardless of pool size or order.
 // Exhausted observers may report unobserved, but may never report a false
 // successful completion or finish another submission.
 std::vector<std::uint64_t> observed;
 for(unsigned i=10;i<42;++i){
  stages[i]=Stage::prepared;hse_submitted(i);
  if(stages[i]==Stage::submitted)observed.push_back(i);
  else assert(stages[i]==Stage::unobserved);
 }
 assert(!observed.empty()&&pending.size()==observed.size());
 for(std::size_t i=observed.size();i>0;--i)finish(unsigned(i-1),(i%2)?1:0);
 for(std::size_t i=0;i<observed.size();++i)
  assert(stages.at(observed[i])==(i%2?Stage::failed:Stage::completed));
 // Pool entry returns only after its earlier callback has actually run.
 pending.clear();stages[100]=Stage::prepared;hse_submitted(100);
 assert(pending.size()==1);finish(0,1);assert(stages.at(100)==Stage::completed);
}
'''
    cpp=tmp_path/'completion.cpp';cpp.write_text(text);binary=tmp_path/'completion'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-no-pie',str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
