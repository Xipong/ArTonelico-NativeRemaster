"""Read and corrupt checkpoints written by the linked runtime save/load API."""
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import zlib

import pytest

P = Path(__file__).resolve().parents[2]
BLOB = Path(os.environ.get('AT1_FONT_BLOB', P / 'game-data/fonts.at1res'))


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, P / 'tools' / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


layout = load('reader_contract', 'native_state_layout.py')
battle = load('battle_contract', 'windows_battle_probe.py')


@pytest.mark.parametrize('version', [66, 70, 71, 72, layout.CURRENT_STATE_VERSION + 1, 0xffffffff])
def test_state_version_refusal_precedes_resource_read(version):
    header = b'PS2STATE' + struct.pack('<I', version)
    with pytest.raises(ValueError, match=rf'PS2STATE v{version}\b.*v{layout.CURRENT_STATE_VERSION}\b.*memory card'):
        layout.read_layout(io.BytesIO(header))


def run(args):
    env = {k:v for k,v in os.environ.items() if not k.startswith("PS2_")}
    result = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=90, env=env)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


@pytest.fixture(scope='module')
def built_state_machine(tmp_path_factory):
    root = tmp_path_factory.mktemp('production-state-layout')
    from test_ee_hotload import build_state_fixture

    sources = [P / 'tests/runtime/native_state_layout_fixture.cpp', *(P / 'native' / name for name in (
        'at1_native_resources.cpp', 'at1_resource_package.cpp', 'at1_resource_file.cpp',
        'at1_native_lzr.cpp', 'at1_native_strings.cpp'))]
    exe = root / 'state-fixture'
    build_state_fixture(exe, sources)
    return root, exe


def test_state_restore_and_rollback_timeline_without_retail_package(built_state_machine):
    root, exe = built_state_machine
    assert run([exe, 'timeline', BLOB, root]).strip() == 'native resource timeline and recovery PASS'


@pytest.fixture(scope='module')
def production(built_state_machine):
    root, exe = built_state_machine
    info = json.loads(run([exe, 'write', BLOB, root]))
    return root, exe, info


@pytest.mark.parametrize('filename', [f'{suffix}.state' for suffix in ('0','2','64','0-inactive')])
def test_actual_writer_offsets_and_both_diagnostic_consumers(production, tmp_path, filename):
    root, exe, info = production
    expected = next(x for x in info if x['file'] == filename)
    source = root / filename
    with source.open('rb') as f:
        parsed = layout.read_layout(f)
    assert parsed.frame == expected['frame']
    # Change only the frame at the diagnostic reader's claimed offset. The
    # independent runtime loader must expose that full-width value to the game.
    advanced = tmp_path / 'advanced.state'
    shutil.copyfile(source, advanced)
    with advanced.open('r+b') as stream:
        stream.seek(parsed.frame_offset)
        stream.write(struct.pack('<Q', 0x100000002))
    assert run([exe, 'read-frame', BLOB, advanced]).strip() == str(0x100000002)
    assert parsed.cpu_pc == expected['pc']
    assert parsed.resource_active == bool(expected['active'])
    assert parsed.resource_pending_count == expected['pending']
    observed = battle.inspect_state(source)
    assert observed['frame'] == expected['frame'] and observed['cpu_pc'] == hex(expected['pc'])
    assert observed['ram_offset'] == parsed.ram_offset and observed['turn_id'] == 17
    assert observed['initiative'] == [{'actor': 17, 'remaining': 15, 'actions': 0}]
    assert observed['actors'][0]['id'] == 77 and observed['actors'][0]['hp_base_44'] == 1234
    card = tmp_path / 'qa.ps2'; card.write_bytes(b'explicit QA fixture, not user card')
    run_dir = tmp_path / 'owned'; run_dir.mkdir()
    before = (source.stat().st_mtime_ns, card.read_bytes())
    resume = layout.prepare_qa_resume(source, card, run_dir, expected['frame'] + 5)
    assert resume['loaded_frame'] == expected['frame'] and resume['planned_advance_frames'] == 5
    assert parsed.version == resume['state_version'] == layout.CURRENT_STATE_VERSION
    assert (run_dir/'resume.state').read_bytes() == source.read_bytes()
    assert (run_dir/'resume.state.ps2').read_bytes() == card.read_bytes()
    assert (source.stat().st_mtime_ns, card.read_bytes()) == before
    for result in (observed, resume):
        assert result['runtime_version_matches'] is True
        assert result['native_load_validated'] is False
        assert result['resource_package_verified'] is False
        assert result['resource_pending_count'] == expected['pending']


@pytest.fixture
def hostile_state(production, tmp_path):
    root, _, _ = production
    source = root / '2.state'
    target = tmp_path / 'hostile.state'
    shutil.copyfile(source, target)
    with target.open('rb') as stream:
        parsed = layout.read_layout(stream)
        stream.seek(0)
        header = bytearray(stream.read(parsed.ram_offset))
    yield target, header, parsed
    target.unlink()


def change_u32(data, at, value):
    struct.pack_into('<I', data, at, value)


DAMAGES = ['prefix-tag', 'active-2', 'hash', 'inactive-hash', 'inactive-pending',
           'empty-dirty', 'frame-low', 'frame-zero-base', 'frame-unaligned', 'frame-oob',
           'name-zero', 'name-oob', 'out-zero', 'out-unaligned', 'out-oob',
           'ordinal', 'name-size', 'stack-out-alias', 'stack-name-alias', 'name-out-alias', 'duplicate']


@pytest.mark.parametrize('damage', DAMAGES)
def test_hostile_prefix_matches_actual_native_structural_guards(production, hostile_state, tmp_path, damage):
    path, data, expected = hostile_state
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
    assert run([production[1], 'load', BLOB, path]).strip() == 'refused'
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path, card, owned, expected.frame+1)
    assert not tuple(owned.iterdir())
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)


@pytest.mark.parametrize('size', [0, 7, 8, 11, 12, 19, 20, 23, 24, 87, 88, 111, 1623, 1624, 1631, 1632, 3087])
def test_prefix_and_cpu_truncation_refused_without_tag_search(production, tmp_path, size):
    with (production[0]/'2.state').open('rb') as f:
        truncated = f.read(size)
    with pytest.raises(ValueError, match='truncated'):
        layout.read_layout(io.BytesIO(truncated))
    path = tmp_path/'truncated.state'; path.write_bytes(truncated)
    assert run([production[1], 'load', BLOB, path]).strip() == 'refused'
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path,card,owned,0x100000003)
    assert not tuple(owned.iterdir())


@pytest.mark.parametrize('damage', ['magic', 'ee', 'shifted-ee', 'page-map', 'wrong-seed', 'version10', f'version{layout.CURRENT_STATE_VERSION-1}',
                                  f'version{layout.CURRENT_STATE_VERSION+1}', 'end', 'frame-short', 'overlapping-end'])
def test_wrong_headers_versions_and_truncated_frame_envelope(production, hostile_state, tmp_path, damage):
    path, _, expected = hostile_state
    ee = expected.cpu_offset-8
    with path.open('r+b') as f:
        if damage == 'magic': f.write(b'BADSTATE')
        elif damage == 'ee': f.seek(ee); f.write(b'wrong\0\0\0')
        elif damage == 'shifted-ee': f.seek(ee); f.write(b'Xee\0\0\0\0\0\0')
        elif damage == 'page-map':
            f.seek(expected.ram.payload-1)
            value = f.read(1)[0]
            f.seek(-1, 1)
            f.write(bytes([value ^ 1]))
        elif damage == 'wrong-seed':
            f.seek(expected.ram_offset+4)
            f.write(struct.pack('<I', 4096))
        elif damage.startswith('version'): f.seek(8); f.write(int(damage[7:]).to_bytes(4,'little'))
        elif damage == 'end': f.seek(-8,2); f.write(b'BADEND!!')
        elif damage == 'frame-short': f.truncate(expected.frame_offset+7)
        else: f.seek(expected.frame_offset+8); f.write(b'end\0\0\0\0\0'); f.truncate()
    with path.open('rb') as f, pytest.raises(ValueError): layout.read_layout(f)
    assert run([production[1], 'load', BLOB, path]).strip() == 'refused'
    with pytest.raises((ValueError, RuntimeError)): battle.inspect_state(path)
    card = tmp_path/'qa.ps2'; card.write_bytes(b'QA')
    owned = tmp_path/'owned'; owned.mkdir()
    with pytest.raises(ValueError): layout.prepare_qa_resume(path,card,owned,expected.frame+1)
    assert not tuple(owned.iterdir())


def test_active_prefix_inspection_is_not_verified_package_load(production):
    path = production[0]/'2.state'
    with path.open('rb') as f: result = layout.read_layout(f)
    assert result.resource_active and not result.metadata()['resource_package_verified']
    assert run([production[1], 'load', BLOB, path]).strip() == 'accepted'
    assert run([production[1], 'load-without-resources', BLOB, path]).strip() == 'refused'


def test_native_caption_cold_boot_policy_precedes_state_io(production):
    assert run([production[1], 'cold-boot-policy', BLOB, production[0]]).strip() == 'caption policy PASS'


def page_directory(size, mask):
    bits = mask.to_bytes((size // 4096 + 7) // 8, 'little')
    return struct.pack('<4I', size, 0, 0, zlib.crc32(bits)) + bits


def test_observer_crosses_literal_and_omitted_pages():
    stream = io.BytesIO(page_directory(layout.RAM_SIZE, 5) + b'A'*4096 + b'B'*4096)
    pages = layout._pages(stream, layout.RAM_SIZE)
    assert stream.tell() == len(stream.getvalue())
    assert pages.read(stream, 4094, 4100) == b'AA' + bytes(4096) + b'BB'
    with pytest.raises(ValueError):
        pages.read(stream, layout.RAM_SIZE-1, 2)
    with pytest.raises(ValueError):
        layout._pages(io.BytesIO(page_directory(16384, 16)), 16384)


def test_qa_resume_refuses_state_changed_between_preflight_and_copy(tmp_path, monkeypatch):
    state=tmp_path/'state'; card=tmp_path/'card'; card.write_bytes(b'owned QA fixture')
    run_dir=tmp_path/'owned';run_dir.mkdir()
    with state.open('wb') as stream:
        stream.write(b'PS2STATE'+struct.pack('<I',layout.CURRENT_STATE_VERSION))
        stream.write(b'at1res\0\0'+bytes(layout.RESOURCE_PREFIX_SIZE-8))
        stream.write(b'ee\0\0\0\0\0\0')
        stream.write(bytes(layout.CPU_SIZE))
        stream.write(page_directory(layout.RAM_SIZE, 0))
        stream.write(page_directory(layout.SCRATCHPAD_SIZE, 0))
        stream.write(bytes(16))
        frame_offset = stream.tell()
        stream.write(struct.pack('<QQ',100,0)+b'end\0\0\0\0\0')
    read=layout.read_layout
    def changed_after_preflight(stream):
        result=read(stream)
        if Path(stream.name)==state:
            with state.open('r+b') as writable:
                writable.seek(frame_offset);writable.write(struct.pack('<Q',500))
        return result
    monkeypatch.setattr(layout,'read_layout',changed_after_preflight)
    with pytest.raises(ValueError,match='checkpoint changed after preflight'):
        layout.prepare_qa_resume(state,card,run_dir,200)
    assert not (run_dir/'card.ps2').exists()
    assert card.read_bytes()==b'owned QA fixture'
