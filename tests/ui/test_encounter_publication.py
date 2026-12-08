"""Real encounter admission uses native publications, with no installed atlas."""
from pathlib import Path
import os
import re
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
    assert result.stderr.count('obsolete viewport')==4,result.stderr
    assert 'encounter finish: live, focus revocation, resize, recovery and strict refusals' in result.stdout


def test_encounter_publication_admission(request):
    elf=os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not elf or not Path(elf).is_file():
        pytest.skip('requires the pinned retail AT1_ELF for the real cold-boot binding')
    binary=request.getfixturevalue('encounter_binary')
    result=subprocess.run([str(binary),elf],check=True,capture_output=True,text=True,timeout=90,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0','AT1_QA_ENCOUNTER_SOURCE':'77:77'})
    observed={}
    case=None
    for line in result.stderr.splitlines():
        if line.startswith('[encounter-case] '):
            assert case is None, result.stderr
            case=line.removeprefix('[encounter-case] ')
        elif 'refusal=' in line:
            assert case is not None and case not in observed, result.stderr
            observed[case]=re.search(r' stage=bind refusal=(\w+) ',line).group(1)
            case=None
        else:
            assert line=='[native-hud-encounter] armed=77:77',result.stderr
    assert case is None,result.stderr
    expected={f'matrix/{count}/{words}/{ready}':
        'installed_atlas_missing' if ready==3 else 'texture_not_published'
        for count in (2,3) for words in ('zero','poisoned') for ready in range(4)}
    expected.update({name:'texture_not_published' for name in (
        'receiver_refused','image_revoked','palette_revoked','renderer_reset',
        'bank_uncommitted','bank_unpublished','palette_count','descriptor_bound')})
    expected.update(direct_color_image='installed_atlas_missing',
        foreign_caller='retail_wrapper_or_list_end',foreign_context='field_ui_context',
        insufficient_budget='call_budget',nested_call='call_depth',
        wide_camp='installed_atlas_missing')
    assert observed==expected,result.stderr
    assert f'{len(expected)} real encounter admission cases;' in result.stdout
