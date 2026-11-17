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


def test_scene_gpu_source_boundaries():
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    draw=source[source.index('    const bool fresh_batch = b.prims.empty();'):]
    assert draw.index('b.prims.append(rec, kPrimWords);')<draw.index('at1_scene_provenance::gpu_shape(')<draw.index('kStreamStep')
    batch=source[source.index('void flush_batch()'):source.index('[[gnu::noinline]] void batch_ranges_now')]
    assert batch.index('g_commands.push_back({kRaster,')<batch.index('at1_scene_provenance::gpu_batch(')<batch.index('b.prims.commit();')
    submit=source[source.index('void submit(WGPUTextureView'):source.index('bool readback_log_enabled()')]
    assert submit.index('finish_tiles(true);')<submit.index('place_shapes();')<submit.index('at1_scene_provenance::gpu_capture(')<submit.index('bench_capture();')
    assert 'static_assert(kPrimWords==28&&kSetupWords==40)' in source

    assert "gpu_snapshot(g_serial,sub.scene)" in source and "sub.scene_submission=g_serial" in source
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


def test_scene_gpu_source_boundaries():
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    draw=source[source.index('    const bool fresh_batch = b.prims.empty();'):]
    assert draw.index('b.prims.append(rec, kPrimWords);')<draw.index('at1_scene_provenance::gpu_shape(')<draw.index('kStreamStep')
    batch=source[source.index('void flush_batch()'):source.index('[[gnu::noinline]] void batch_ranges_now')]
    assert batch.index('g_commands.push_back({kRaster,')<batch.index('at1_scene_provenance::gpu_batch(')<batch.index('b.prims.commit();')
    submit=source[source.index('void submit(WGPUTextureView'):source.index('bool readback_log_enabled()')]
    assert submit.index('finish_tiles(true);')<submit.index('place_shapes();')<submit.index('at1_scene_provenance::gpu_capture(')<submit.index('bench_capture();')
    assert 'static_assert(kPrimWords==28&&kSetupWords==40)' in source

    assert "gpu_snapshot(g_serial,sub.scene)" in source and "sub.scene_submission=g_serial" in source


def test_production_queue_completion(tmp_path):
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    function=source[source.index('bool wait_gpu() {'):source.index('void bench_start() {')]
    stub=r'''
#include <cassert>
using WGPUQueueWorkDoneStatus=int; using WGPUStringView=int;
constexpr int WGPUQueueWorkDoneStatus_Success=1,WGPUCallbackMode_AllowProcessEvents=2;
struct WGPUQueueWorkDoneCallbackInfo {int mode{};void (*callback)(int,int,void*,void*){};void *userdata1{};};
#define WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT {}
int g_queue=1,status=0,sequence=0;WGPUQueueWorkDoneCallbackInfo pending;
namespace post {void drain(){assert(sequence==0);sequence=1;}}
void wgpuQueueOnSubmittedWorkDone(int q,WGPUQueueWorkDoneCallbackInfo c){assert(q==1&&sequence==1);sequence=2;pending=c;}
void wait_until(const bool &done){assert(sequence==2&&!done);pending.callback(status,0,pending.userdata1,nullptr);assert(done);sequence=3;}
'''
    text=stub+function+r'''
int main(){for(int code=0;code<5;++code){status=code;sequence=0;assert(wait_gpu()==(code==1));assert(sequence==3);}}
'''
    cpp=tmp_path/'completion.cpp';cpp.write_text(text);binary=tmp_path/'completion'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-no-pie',str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    verifier=source[source.index('void verify_isolated_replay_impl()'):source.index('void verify_isolated_replay()')]
    assert verifier.index('if(!wait_gpu())')<verifier.index('gpu_completed(sub.scene_submission)')<verifier.index('g_replay->run(')
    assert 'if(ok)ok=wait_gpu();' in verifier
