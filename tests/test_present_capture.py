"""CPU execution of the production native-present capture lifecycle."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_capture_request_lifecycle(tmp_path):
    binary=tmp_path/'present-capture'
    runtime=ROOT/'upstream/runtime/runtime'
    command=[*shlex.split(os.environ.get('CXX','c++')),'-std=c++20','-Wall','-Wextra','-Werror',
             '-I'+str(runtime/'src'),'-I'+str(runtime/'include'),
             '-I'+str(ROOT/'tests/vendor/wgpu-native/include'),
             str(ROOT/'tests/present_capture_cpu.cpp'),'-o',str(binary)]
    compile_result=subprocess.run(command,capture_output=True,text=True,timeout=90)
    assert compile_result.returncode==0,compile_result.stdout+compile_result.stderr
    run=subprocess.run([str(binary),str(tmp_path)],capture_output=True,text=True,timeout=20)
    assert run.returncode==0,run.stdout+run.stderr
    assert 'PASS requested capture lifecycle' in run.stdout
