"""Real encounter admission uses native publications, with no installed atlas."""
from pathlib import Path
import os
import shlex
import subprocess
import pytest

ROOT=Path(__file__).resolve().parents[2]


@pytest.fixture(scope='module')
def encounter_binary(tmp_path_factory):
    binary=tmp_path_factory.mktemp('encounter-publication')/'encounter-publication'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(ROOT/'tests/ui/native_encounter_publication_cpu.cpp'),str(ROOT/'native/at1_widescreen.cpp'),
        str(ROOT/'upstream/runtime/runtime/src/at1_encounter_gauge.cpp'),
        '-o',str(binary)],check=True,timeout=120)
    return binary


def test_encounter_finish_viewport_revocation(encounter_binary):
    result=subprocess.run([str(encounter_binary),'--finish'],check=True,capture_output=True,text=True,timeout=30,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'})
    assert 'encounter finish: live, focus revocation, resize, recovery and strict refusals' in result.stdout


def test_encounter_publication_admission(request):
    elf=os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not elf or not Path(elf).is_file():
        pytest.skip('requires the pinned retail AT1_ELF for the real cold-boot binding')
    binary=request.getfixturevalue('encounter_binary')
    result=subprocess.run([str(binary),elf],check=True,capture_output=True,text=True,timeout=90,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'})
    assert '30 real encounter admission cases;' in result.stdout
