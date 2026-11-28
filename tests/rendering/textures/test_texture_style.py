"""Real Consumer admission: per-image profile binding, no original game files."""
from pathlib import Path
import os
import subprocess
ROOT=Path(__file__).resolve().parents[3]
GPU=ROOT/'upstream/runtime/runtime/src/gs/gpu'
def test_content_bound_profile(tmp_path):
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-pthread']
    if os.environ.get('AT1_HD_SANITIZE')=='1':flags+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    exe=tmp_path/'style'
    subprocess.run(['g++',*flags,'-I'+str(GPU),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'src'),str(ROOT/'tests/rendering/textures/native_texture_style.cpp'),str(GPU/'at1_hd_textures.cpp'),'-o',str(exe)],check=True)
    r=subprocess.run([str(exe),str(tmp_path/'fixtures')],text=True,capture_output=True)
    assert r.returncode==0,r.stdout+r.stderr
    print(r.stdout)

def test_real_submit_descriptor_policy_does_not_mutate_guest_setup():
    source=(ROOT/'upstream/runtime/runtime/src/gs/gpu/at1_hd_gpu.inc').read_text()
    assert 'sw,sh,at1::hd::art_descriptor_format(im->art_profile,im->format)' in source
    assert 'art_sampling_flags' not in source
    assert 'art_profiles' not in source
    # The PC scene shader is the only replacement sampler. HDQuality exercises
    # descriptor decoding and nearest/bilinear taps against the Pillow oracle.
    hw=(GPU/'hwdraw.wgsl').read_text()
    sampler=hw.split('fn pc_hd_sample(',1)[1].split('fn ',1)[0]
    assert '(scene_arena[setups[b + 42u] + 7u] & 256u) != 0u' in sampler
    assert 'material && (scene_arena[image + 7u] & 256u) == 0u' in hw
