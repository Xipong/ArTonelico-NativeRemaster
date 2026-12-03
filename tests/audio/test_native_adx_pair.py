"""Real retail ADX sample-pair AOT differential; no playback device required."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_audio_units as hooks
sys.path.insert(0,str(ROOT/'tests'))
from audio_adapter_source import adapter_source, mutate_adapter


def test_native_adx_pair_production_binding_and_cpu(tmp_path):
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not raw or not elf.is_file():
        pytest.skip('AT1_GENERATED and AT1_ELF required for actual retail AOT differential')
    raw = Path(raw)
    from instrument_card_units import CARD_GATE, CONTROLLER_GATE, omit_driver
    from instrument_controller_units import translate_unit
    boot_unit = 'unit_0002.cpp'
    boot = omit_driver(translate_unit('0002', (raw / boot_unit).read_text()))
    boot_with_audio, _, _ = hooks.instrument_sequences(boot_unit, boot, elf.read_bytes())
    assert CONTROLLER_GATE + CARD_GATE in boot_with_audio
    assert 'c.r[4].w[0] >= 6u && c.r[4].w[0] <= 11u' in boot_with_audio
    assert 'at1_sound_control::omit_sound_module(c)' in boot_with_audio
    with pytest.raises(ValueError, match='retail owner drift'):
        hooks.instrument_sequences(boot_unit, boot.replace(CONTROLLER_GATE + CARD_GATE, CARD_GATE + CONTROLLER_GATE),
                                   elf.read_bytes())
    binding = hooks.snapshot(raw, elf)
    output = tmp_path / 'instrumented'
    receipt = hooks.instrument(raw, output, elf, binding)
    from build_windows import SLICE_FORMATS
    assert receipt['format'] == SLICE_FORMATS['audio'] == 'at1-audio-native-block-v8'
    import package_port
    assert receipt['hooks'].keys() == package_port.audio_hook_pcs()
    assert receipt['hooks']['003BFEB8']['name'] == 'native_adx_pair'
    assert receipt['hooks']['0014C950']['name'] == 'begin_movie'
    assert receipt['hooks']['0014CA60']['name'] == 'end_movie'
    movie = (output / 'unit_0013.cpp').read_text()
    before = movie.index('ps2::at1_sound_control::begin_movie();')
    play = movie.index('0x0014CFE4u', before)
    after = movie.index('ps2::at1_sound_control::end_movie();', play)
    assert 'L_0014CA80:' in movie[after:]
    assert '0x0035C278u' not in movie
    driver = (output / 'unit_0097.cpp').read_text()
    assert all(f'L_{pc}:' not in driver for pc in ('0035C120', '0035C278', '0035C600', '0035C838'))
    original = (raw / 'unit_00AF.cpp').read_text()
    native = (output / 'unit_00AF.cpp').read_text()
    for ext in ('cpp', 'hpp'):
        owner = f'native/at1_native_music.{ext}'
        assert receipt['adapter_sources'][owner] == hashlib.sha256((ROOT / owner).read_bytes()).hexdigest()
    a, b = original.index('L_003BFEB8:\n'), original.index('L_003BFF68:\n')
    end = original.index('    set32(c.r[10], c.r[10].w[0] + 1u);', b)
    # Extract only actual generated code; do not hand-author a reference decoder.
    inc = ''
    for name,body in [('original_pair',original[a:b]+'L_003BFF68: return;\n'),
                      ('original_loop',original[a:end]),
                      ('native_loop',native[native.index('L_003BFEB8:\n'):native.index('    set32(c.r[10], c.r[10].w[0] + 1u);',native.index('L_003BFF68:\n'))])]:
        inc += 'namespace '+name+' {using namespace ps2;void run(Cpu &c){'+body.replace('ps2::at1_native_music::decode_adx_pair(c)','ps2::pair(c)').replace('AT1_ADX_MONO_BLOCK_DONE:\n','')+'}}\n'
    (tmp_path/'native_adx_pair_aot.inc').write_text(inc)
    binary = tmp_path/'pair'
    cmd = [*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label',
           '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
           str(ROOT/'tests/audio/native_adx_pair_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(binary)]
    if os.environ.get('AT1_ADX_SANITIZE') == '1':
        cmd += ['-fsanitize=undefined','-fno-sanitize-recover=all']
    built = subprocess.run(cmd,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    run = subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=180)
    assert run.returncode == 0,run.stdout+run.stderr
    import json
    result = json.loads(run.stdout)
    assert result['cases']==1307 and result['native_pairs']>1307 and result['preemptions']==30
    # A wrong cycle charge MUST be caught by the entire-CPU differential.
    mutant = tmp_path/'wrong-cost.cpp'
    mutant.write_text(mutate_adapter(ROOT,'c.budget-=38+','c.budget-=37+'))
    wrong = [str(mutant) if x==str(ROOT/'native/at1_native_music.cpp') else str(tmp_path/'wrong') if x==str(binary) else x for x in cmd]
    built = subprocess.run(wrong,capture_output=True,text=True,timeout=90)
    assert built.returncode == 0,built.stdout+built.stderr
    red = subprocess.run([str(tmp_path/'wrong'),str(elf)],capture_output=True,text=True,timeout=30)
    assert red.returncode==1 and 'ADX pair check' in red.stderr,red.stdout+red.stderr
    # Do not accept a generated source mutation, even with its own fresh inventory.
    broken=tmp_path/'broken';broken.mkdir()
    for name in binding['files']:
        if name=='unit_00AF.cpp':
            (broken/name).write_text(original.replace('L_003BFEB8:\n','L_003BFEB8:\n    c.budget -= 1;\n'))
        else:
            os.symlink((raw/name).resolve(),broken/name)
    try:
        hooks.instrument(broken,tmp_path/'refused',elf,hooks.snapshot(broken,elf))
    except ValueError:
        pass
    else:
        raise AssertionError('drifted decoder source was admitted')
    result.update(elf_leaf_sha256=hooks.ADX_PAIR_ELF_SHA256,aot_sha256=hooks.ADX_PAIR_AOT_SHA256,red_wrong_cost_exit=red.returncode)
    if os.environ.get('AGENT_OUT_DIR'):
        Path(os.environ['AGENT_OUT_DIR'],'native-adx-pair.json').write_text(json.dumps(result)+'\n')


@pytest.fixture(scope='module')
def audio_archive(request):
    """Verify audio receipts with rehashed ZIP and downstream texture-label bindings."""
    import json
    import zipfile
    from test_package_port import ExportTests, port

    fixture = ExportTests()
    request.addfinalizer(fixture.doCleanups)
    fixture.setUp()
    fixture.call()
    audio_name = port.SLICE_RECEIPTS['audio']
    audio_member = 'diagnostics/build/' + audio_name
    label_member = 'diagnostics/build/' + port.build_helper().TEXTURE_LABEL_RECEIPT
    with zipfile.ZipFile(fixture.destination) as archive:
        original = json.loads(archive.read(audio_member))
        label_bytes = archive.read(label_member)

    def verify(record):
        audio_bytes = json.dumps(record).encode()
        sha = hashlib.sha256(audio_bytes).hexdigest()
        label = json.loads(label_bytes)
        label['input']['files'][audio_name] = label['files'][audio_name] = sha

        def rebind(manifest):
            provenance = manifest['provenance']
            for group in ('native_pipeline', 'native_slices'):
                provenance[group]['audio']['receipt'] = manifest['files'][audio_member]
            provenance['native_pipeline']['texture_label']['receipt'] = manifest['files'][label_member]
            provenance['texture_label_hooks']['receipt'] = manifest['files'][label_member]

        rewritten = fixture.rewrite_archive({audio_member: audio_bytes, label_member: json.dumps(label).encode()}, rebind)
        return port.verify_archive(rewritten)

    assert verify(original)['membership_crc_sha256_verified']
    return original, verify


def test_native_adx_pair_receipt_consumers(audio_archive):
    record, verify = audio_archive
    assert record['format'] == 'at1-audio-native-block-v8'
    roster = record['hooks']
    assert len(roster) == 53
    assert {'00108C30', '001437B8', '00143800', '00143864', '00143A1C', '00147638',
            '001477E4', '00148894', '0014C950', '0014CA60'} <= roster.keys()
    for change in ({'format': 'at1-audio-passive-v1'},
                   {'hooks': dict(list(roster.items())[:-1])},
                   {'hooks': {**roster, 'FFFFFFFF': {}}},
                   {'hooks': list(roster)}):
        with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: audio'):
            verify({**record, **change})


def test_native_adx_receipt_rejects_same_count_address_substitution(audio_archive):
    record, verify = audio_archive
    roster = record['hooks'].copy()
    assert '003BFEBC' not in roster
    roster['003BFEBC'] = roster.pop('003BFEB8')
    assert len(roster) == len(record['hooks']) == 53
    with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: audio'):
        verify({**record, 'hooks': roster})
