from pathlib import Path
import subprocess
import os
ROOT=Path(__file__).resolve().parents[1]


def test_scene_provenance_cpu(tmp_path):
    binary=tmp_path/'provenance'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/scene_provenance_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))


def test_scene_provenance_wiring():
    assert (ROOT/'native/at1_scene_provenance.hpp').read_bytes()==(ROOT/'upstream/runtime/runtime/include/at1_scene_provenance.hpp').read_bytes()
    source=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    start=source.index('    case 2: {\n')
    stop=source.index('    case 9:',start)
    branch=source[start:stop]
    assert branch.count('at1_scene_provenance::observe_dma(')==1
    assert branch.index('observe_dma(')<branch.index('at1::native_packets::Message')
    assert 'gif::transfer_native(message);' in branch and 'gif::transfer(3, data, qwc);' in branch
    header=(ROOT/'native/at1_scene_provenance.hpp').read_text()
    assert 'at1_native_packets' not in header and 'gif::' not in header and 'gs::' not in header

    for path in ("tools/build_windows.py","tools/package_port.py","tools/resource_profile.py"):
        assert "at1_scene_provenance.hpp" in (ROOT/path).read_text()
