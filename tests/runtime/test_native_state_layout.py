"""CPU-only real writer/diagnostic contract, not whole-machine/native-load QA.

The exact machine_state/caption policy, Stream, Cpu and Session compile unchanged.
Later subsystem serializers and other cold-boot policies are no-op boundaries.
Big temporary states/executables are removed by agent-storage; retain only JSON.
"""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest

P = Path(__file__).resolve().parents[2]
R = Path(os.environ.get('AT1_RUNTIME', P / 'upstream/runtime')) / 'runtime'
BLOB = Path(os.environ.get('AT1_FONT_BLOB', P / 'game-data/fonts.at1res'))


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, P / 'tools' / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


layout = load('reader_contract', 'native_state_layout.py')
battle = load('battle_contract', 'windows_battle_probe.py')


def run(args):
    result = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


@pytest.fixture(scope='module')
def built_state_machine(tmp_path_factory):
    root = tmp_path_factory.mktemp('production-state-layout')
    sources = [P / 'tests/runtime/native_state_layout_fixture.cpp', *(P / 'native' / name for name in (
        'at1_native_resources.cpp', 'at1_resource_package.cpp', 'at1_resource_file.cpp',
        'at1_native_lzr.cpp', 'at1_native_strings.cpp', 'at1_card_service.cpp'))]
    inputs = [R / 'src/system.cpp', R / 'include/ps2/state.hpp', R / 'include/ps2/cpu.hpp',
              R / 'include/ps2/memory.hpp', R / 'include/at1_display_source.hpp',
              R / 'include/at1_hip_textures.hpp', R / 'include/at1_model_collection.hpp', R / 'include/at1_tim2_transfer.hpp',
              R / 'include/at1_game_cadence.hpp', R / 'include/at1_frame_finish_source.hpp',
              R / 'include/at1_field_rooms.hpp',
              R / 'include/source_memory_revision.hpp', *(P / 'native' / name for name in (
                  'at1_native_resources.hpp', 'at1_resource_file.hpp', 'at1_native_lzr.hpp',
                  'at1_native_strings.hpp', 'at1_display_resources.hpp', 'at1_actor_projection.hpp',
                  'at1_battle_targets.hpp', 'at1_battle_targets_source.hpp', 'at1_battle_initiative.hpp',
                  'at1_battle_admission.hpp',
                  'at1_room_tick.hpp',
                  'at1_room_tick_source.hpp',
                  'at1_field_collision.hpp', 'at1_field_grid.hpp', 'at1_geometry.hpp',
                  'at1_hse_timeline.hpp', 'at1_room_objects.hpp', 'at1_room_objects_source.hpp',
                  'at1_room_geometry.hpp', 'at1_room_volume_index.hpp',
                  'at1_scene_registry.hpp', 'at1_card_service.hpp')), *sources]
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
    source = inputs[0].read_text()
    body = re.search(r'^void machine_state\(state::Stream &s\) \{.*?^\}', source, re.M | re.S)[0]
    constants = '\n'.join(re.findall(r'^constexpr .* kState(?:Magic|Version).*;', source, re.M))
    cold_boot = re.search(r'^bool native_labels_cold_boot\(\) \{.*?^\}', source, re.M | re.S)[0]
    helpers = [re.search(pattern, source, re.M | re.S)[0] for pattern in (
        r'^enum class TimelineOperation.*?;',
        r'^const char \*timeline_admission_error\(.*?^\}',
        r'^const char \*state_header_error\(.*?^\}',
        r'^const char \*state_envelope_error\(.*?^\}',
        r'^void machine_state_prefix\(.*?^\}',
        r'^void preflight_state_load\(.*?^\}',
        r'^void retire_native_timeline\(.*?^\}',
        r'^static bool load_state_data\(.*?^\}',
    )]
    extracted = '\n'.join((constants, cold_boot, *helpers[:-1], body, helpers[-1], ''))
    (root / 'production_machine_state.inc').write_text(extracted)
    exe = root / 'state-fixture'
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'a host C++20 compiler is required'
    run([*compiler, '-std=c++20', '-O1', '-g0', '-I'+str(root), '-I'+str(P/'native'),
         '-I'+str(R/'include'), '-I'+str(R/'src'), '-I'+str(R.parent/'engine/include'), *sources, '-o', exe])
    yield root, exe, hashes, extracted, compiler
    assert {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs} == hashes


def test_state_restore_and_rollback_timeline_without_retail_package(built_state_machine):
    root, exe, *_ = built_state_machine
    assert run([exe, 'timeline', BLOB, root]).strip() == 'native resource timeline and recovery PASS'


@pytest.fixture(scope='module')
def production(built_state_machine):
    assert os.environ.get('AGENT_OBJ_DIR'), 'run through agent-storage'
    root, exe, hashes, extracted, compiler = built_state_machine
    info = json.loads(run([exe, 'write', BLOB, root]))
    assert info['cpu_size'] == layout.CPU_SIZE and info['pc_offset'] == layout.CPU_PC_OFFSET
    assert tuple(info['name_sizes']) == layout.RESOURCE_NAME_SIZES
    snapshots = []
    for state in info['states']:
        path = root / state['file']
        with path.open('rb') as f:
            header = f.read(state['ram_offset'])
            f.seek(state['frame_offset']); clocks = f.read(16)
        snapshots.append(dict(**state, header_cpu_hex=header.hex(), frame_iop_hex=clocks.hex(),
                              size=path.stat().st_size))
    receipt = dict(scope=__doc__, source_sha256=hashes,
                   machine_state_excerpt_sha256=hashlib.sha256(extracted.encode()).hexdigest(),
                   compiler=run([*compiler, '--version']).splitlines()[0],
                   binary_sha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                   blob_sha256=hashlib.sha256(BLOB.read_bytes()).hexdigest(),
                   cases=snapshots)
    (Path(os.environ['AGENT_OUT_DIR']) / 'production-layout.json').write_text(json.dumps(receipt, indent=2)+'\n')
    return root, exe, info


@pytest.mark.parametrize('filename', [f'v{layout.CURRENT_STATE_VERSION}-{suffix}.state' for suffix in ('0','2','64','0-inactive')])
def test_actual_writer_offsets_and_both_diagnostic_consumers(production, tmp_path, filename):
    root, exe, info = production
    expected = next(x for x in info['states'] if x['file'] == filename)
    source = root / filename
    with source.open('rb') as f:
        parsed = layout.read_layout(f)
    for key in ('cpu_offset', 'ram_offset', 'frame_offset', 'frame'):
        assert getattr(parsed, key) == expected[key]
    assert parsed.cpu_pc == expected['pc']
    assert parsed.resource_active == bool(expected['active'])
    assert parsed.resource_pending_count == expected['pending']
    observed = battle.inspect_state(source)
    assert observed['frame'] == expected['frame'] and observed['cpu_pc'] == hex(expected['pc'])
    assert observed['ram_offset'] == expected['ram_offset'] and observed['turn_id'] == 17
    assert observed['initiative'] == [{'actor': 17, 'remaining': 15, 'actions': 0}]
    assert observed['actors'][0]['id'] == 77 and observed['actors'][0]['hp_base_44'] == 1234
    card = tmp_path / 'qa.ps2'; card.write_bytes(b'explicit QA fixture, not user card')
    run_dir = tmp_path / 'owned'; run_dir.mkdir()
    before = (source.stat().st_mtime_ns, card.read_bytes())
    resume = layout.prepare_qa_resume(source, card, run_dir, expected['frame'] + 5)
    assert resume['loaded_frame'] == expected['frame'] and resume['planned_advance_frames'] == 5
    assert resume['state_version'] == int(filename[1:3])
    assert (run_dir/'resume.state').read_bytes() == source.read_bytes()
    assert (run_dir/'resume.state.ps2').read_bytes() == card.read_bytes()
    assert (source.stat().st_mtime_ns, card.read_bytes()) == before
    for result in (observed, resume):
        assert result['runtime_version_matches'] is True
        assert result['native_load_validated'] is False
        assert result['resource_package_verified'] is False
        assert result['resource_pending_count'] == expected['pending']


# A fixed source-writer prefix, not an independent Python serializer. The opaque
# subsystem tail is deliberately sparse; these controls assert preflight only.
def envelope(production, tmp_path, prefix=None):
    root, _, info = production
    expected = next(x for x in info['states'] if x['file'] == f'v{layout.CURRENT_STATE_VERSION}-2.state')
    source = root / expected['file']
    with source.open('rb') as f:
        header = bytearray(f.read(expected['ram_offset']))
        f.seek(expected['frame_offset']); clocks = f.read(16)
    if prefix is not None:
        header[:len(prefix)] = prefix
    target = tmp_path / 'hostile.state'
    with target.open('wb') as f:
        f.write(header); f.seek(expected['frame_offset']); f.write(clocks)
        f.seek(source.stat().st_size-8); f.write(b'end\0\0\0\0\0')
    return target, header, expected


def change_u32(data, at, value):
    import struct
    struct.pack_into('<I', data, at, value)


DAMAGES = ['prefix-tag', 'active-2', 'hash', 'inactive-hash', 'inactive-pending',
           'empty-dirty', 'frame-low', 'frame-zero-base', 'frame-unaligned', 'frame-oob',
           'name-zero', 'name-oob', 'out-zero', 'out-unaligned', 'out-oob',
           'ordinal', 'name-size', 'stack-out-alias', 'stack-name-alias', 'name-out-alias', 'duplicate']


@pytest.mark.parametrize('damage', DAMAGES)
def test_hostile_prefix_matches_actual_native_structural_guards(production, tmp_path, damage):
    path, data, expected = envelope(production, tmp_path)
    import struct
    rows = [12+76+i*24 for i in range(64)]
    first = next(at for at in rows if struct.unpack_from('<I', data, at)[0])
    second = next(at for at in rows if at > first and struct.unpack_from('<I', data, at)[0])
    frame, name, out, caller, ordinal, name_size = struct.unpack_from('<6I', data, first)
    if damage == 'prefix-tag': data[12:20] = b'other\0\0\0'
    elif damage == 'active-2': change_u32(data, 20, 2)
    elif damage == 'hash': data[24] ^= 1
    elif damage == 'inactive-hash': change_u32(data, 20, 0)
    elif damage == 'inactive-pending': change_u32(data, 20, 0); data[24:88] = bytes(64)
    elif damage == 'empty-dirty': change_u32(data, rows[0]+4, 1)
    elif damage == 'duplicate': data[second:second+24] = data[first:first+24]
    else:
        field, value = {'frame-low':(0,16), 'frame-zero-base':(0,7888), 'frame-unaligned':(0,frame+1),
                        'frame-oob':(0,layout.RAM_SIZE), 'name-zero':(1,0),
                        'name-oob':(1,layout.RAM_SIZE-1), 'out-zero':(2,0),
                        'out-unaligned':(2,out+1), 'out-oob':(2,layout.RAM_SIZE),
                        'ordinal':(4,9), 'name-size':(5,name_size+1),
                        'stack-out-alias':(2,frame), 'stack-name-alias':(1,frame),
                        'name-out-alias':(2,name)}[damage]
        change_u32(data, first+field*4, value)
    with path.open('r+b') as f: f.write(data)
    with path.open('rb') as f, pytest.raises(ValueError, match='AT1RES|at1res'):
        layout.read_layout(f)
    assert run([production[1], 'prefix', BLOB, path]).strip() == 'refused'
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path, card, owned, expected['frame']+1)
    assert not tuple(owned.iterdir())
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)


@pytest.mark.parametrize('size', [0, 7, 8, 11, 12, 19, 20, 23, 24, 87, 88, 111, 1623, 1624, 1631, 1632, 3087])
def test_prefix_and_cpu_truncation_refused_without_tag_search(production, tmp_path, size):
    with (production[0]/f'v{layout.CURRENT_STATE_VERSION}-2.state').open('rb') as f:
        truncated = f.read(size)
    with pytest.raises(ValueError, match='truncated'):
        layout.read_layout(io.BytesIO(truncated))
    path = tmp_path/'truncated.state'; path.write_bytes(truncated)
    # Compare a complete version header + partial resource prefix against the
    # real native resource reader; later EE/CPU rejection belongs to preflight.
    if 12 <= size < 12 + layout.RESOURCE_PREFIX_SIZE:
        assert run([production[1], 'prefix', BLOB, path]).strip() == 'refused'
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path,card,owned,0x100000003)
    assert not tuple(owned.iterdir())


@pytest.mark.parametrize('damage', ['magic', 'ee', 'shifted-ee', 'version10', f'version{layout.CURRENT_STATE_VERSION-1}',
                                  f'version{layout.CURRENT_STATE_VERSION+1}', 'end', 'frame-short', 'overlapping-end'])
def test_wrong_headers_versions_and_truncated_frame_envelope(production, tmp_path, damage):
    path, data, expected = envelope(production, tmp_path)
    ee = expected['cpu_offset']-8
    with path.open('r+b') as f:
        if damage == 'magic': f.write(b'BADSTATE')
        elif damage == 'ee': f.seek(ee); f.write(b'wrong\0\0\0')
        elif damage == 'shifted-ee': f.seek(ee); f.write(b'Xee\0\0\0\0\0\0')
        elif damage.startswith('version'): f.seek(8); f.write(int(damage[7:]).to_bytes(4,'little'))
        elif damage == 'end': f.seek(-8,2); f.write(b'BADEND!!')
        elif damage == 'frame-short': f.truncate(expected['frame_offset']+7)
        else: f.seek(expected['frame_offset']+8); f.write(b'end\0\0\0\0\0'); f.truncate()
    with path.open('rb') as f, pytest.raises(ValueError): layout.read_layout(f)
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path,card,owned,expected['frame']+1)
    assert not tuple(owned.iterdir())


def test_active_prefix_inspection_is_not_verified_package_load(production):
    path = production[0]/f'v{layout.CURRENT_STATE_VERSION}-2.state'
    with path.open('rb') as f: result = layout.read_layout(f)
    assert result.resource_active and not result.metadata()['resource_package_verified']
    assert run([production[1], 'prefix', BLOB, path]).strip() == 'accepted'
    assert run([production[1], 'prefix-missing', BLOB, path]).strip() == 'refused'


def test_native_caption_cold_boot_policy_precedes_state_io(production):
    result = json.loads(run([production[1], 'cold-boot-policy', BLOB, production[0]]))
    assert result == {'refused_before_io': 6, 'inactive_writer_accepted': True}
