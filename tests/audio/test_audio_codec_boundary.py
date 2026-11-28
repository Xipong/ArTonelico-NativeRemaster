"""Compile the native codec with standard library only; no PS2 headers/stubs."""
import os
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[2]

def test_codec_without_guest_runtime(tmp_path):
    # The reference is a frozen pre-refactor mathematical implementation, not
    # the new codec or a generated-instruction behavioral claim.
    compiler=os.environ.get('CXX','g++')
    cmd=[compiler,'-std=c++20','-O2','-Wall','-Wextra','-Werror','-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests'),str(ROOT/'tests/audio/audio_codec_cpu.cpp'),'-o',str(tmp_path/'codec')]
    if os.environ.get('AT1_AUDIO_CODEC_SANITIZE')=='1':cmd+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    subprocess.run(cmd,check=True,capture_output=True,text=True)
    result=subprocess.run([str(tmp_path/'codec')],check=True,capture_output=True,text=True)
    assert 'codec vectors 8192' in result.stdout
    header=(ROOT/'native/at1_audio_codec.hpp').read_text()
    assert 'ps2/' not in header and 'Cpu' not in header and 'c.budget' not in header
    assert not (ROOT/'upstream/runtime/runtime/include/at1_audio_codec.hpp').exists()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_audio_codec.hpp' in (ROOT/'upstream/runtime/CMakeLists.txt').read_text()
    for name,folder in [('at1_audio_adx.inc','include'),('at1_native_music.cpp','src')]:
        assert not (ROOT/'upstream/runtime/runtime'/folder/name).exists()
    for file in ('build_windows.py','package_port.py','instrument_audio_units.py'):
        assert 'at1_audio_codec.hpp' in (ROOT/'tools'/file).read_text()

def test_production_adapters_unchanged(tmp_path):
    cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
         '-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
         str(ROOT/'tests/audio/audio_codec_adapter_cpu.cpp'),'-o',str(tmp_path/'adapter')]
    if os.environ.get('AT1_AUDIO_CODEC_SANITIZE')=='1':cmd+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    subprocess.run(cmd,check=True,capture_output=True,text=True)
    result=subprocess.run([str(tmp_path/'adapter')],check=True,capture_output=True,text=True,timeout=120)
    assert '200 full CPU/RAM cases' in result.stdout
