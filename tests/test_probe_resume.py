"""Isolated QA-copy preflight, not proof that synthetic machine state can resume."""
import hashlib
import importlib.util
from pathlib import Path
import struct

import pytest

TOOL = Path(__file__).resolve().parents[1] / 'tools/native_state_layout.py'
spec = importlib.util.spec_from_file_location('probe_resume', TOOL)
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
def frame_offset(version):
    return (12 + (m.RESOURCE_PREFIX_SIZE if version >= 12 else 0) + 8 +
            m.CPU_SIZE + m.RAM_SIZE + m.SCRATCHPAD_SIZE + 16)


def sources(tmp_path, frame=41999, version=m.CURRENT_STATE_VERSION):
    state, card = tmp_path/'source.state', tmp_path/'source.ps2'
    # Sparse preflight fixture: the native machine reader owns full validation.
    with state.open('wb') as f:
        f.write(b'PS2STATE'+struct.pack('<I',version))
        if version >= 12:
            f.write(b'at1res\0\0'+bytes(m.RESOURCE_PREFIX_SIZE-8))
        f.write(b'ee\0\0\0\0\0\0')
        f.seek(frame_offset(version)); f.write(struct.pack('<Q',frame))
        f.seek(frame_offset(version)+32); f.write(b'end\0\0\0\0\0')
    card.write_bytes(b'explicit disposable QA card')
    run = tmp_path/'owned'; run.mkdir()
    return state, card, run


def test_resume_copies_sources_and_counts_absolute_frames(tmp_path):
    state, card, run = sources(tmp_path)
    originals = {p:hashlib.sha256(p.read_bytes()).hexdigest() for p in (state,card)}
    r = m.prepare_qa_resume(state,card,run,48000)
    assert r['loaded_frame']==41999 and r['planned_advance_frames']==6001
    assert r['absolute_stop_frame']==48000 and not r['source_paths_passed_to_runtime']
    assert r['state_sha256']==originals[state] and r['card_sha256']==originals[card]
    assert r['state_version'] == m.CURRENT_STATE_VERSION and not r['native_load_validated']
    assert not r['resource_package_verified']
    assert (run/'resume.state.ps2').read_bytes()==card.read_bytes()
    (run/'card.ps2').write_bytes(b'changed by hypothetical native QA save')
    assert (run/'resume.state.ps2').read_bytes()==card.read_bytes()
    assert all(hashlib.sha256(p.read_bytes()).hexdigest()==digest for p,digest in originals.items())


@pytest.mark.parametrize('damage',['magic','version','tag','end','short'])
def test_resume_refuses_bad_preflight_without_copies(tmp_path,damage):
    state,card,run=sources(tmp_path)
    ee_offset = 12 + m.RESOURCE_PREFIX_SIZE
    with state.open('r+b') as f:
        if damage=='short': f.truncate(12)
        else:
            at,value={'magic':(0,b'BADSTATE'),'version':(8,struct.pack('<I',10)),
                      'tag':(ee_offset,b'other\0\0\0'),'end':(frame_offset(m.CURRENT_STATE_VERSION)+32,b'BADEND!!')}[damage]
            f.seek(at); f.write(value)
    with pytest.raises(ValueError): m.prepare_qa_resume(state,card,run,48000)
    assert not tuple(run.iterdir())


@pytest.mark.parametrize('stop',[1,41999])
def test_resume_refuses_nonadvancing_limit(tmp_path,stop):
    state,card,run=sources(tmp_path)
    with pytest.raises(ValueError,match='absolute'): m.prepare_qa_resume(state,card,run,stop)
    assert not tuple(run.iterdir())


def test_resume_refuses_existing_target_without_overwrite(tmp_path):
    state,card,run=sources(tmp_path)
    (run/'card.ps2').write_bytes(b'existing protected output')
    with pytest.raises(ValueError,match='overwrite'): m.prepare_qa_resume(state,card,run,48000)
    assert (run/'card.ps2').read_bytes()==b'existing protected output'
    assert not (run/'resume.state').exists()


@pytest.mark.parametrize('version', [11, 15, m.CURRENT_STATE_VERSION - 1])
def test_preflight_refuses_archived_checkpoints_without_copies(tmp_path, version):
    state, card, run = sources(tmp_path, version=version)
    sources_before = {path: hashlib.sha256(path.read_bytes()).digest() for path in (state, card)}
    with state.open('rb') as f, pytest.raises(ValueError, match='requires native state version'):
        m.read_layout(f)
    with pytest.raises(ValueError, match='requires native state version'):
        m.prepare_qa_resume(state, card, run, 48000)
    assert not tuple(run.iterdir())
    assert all(hashlib.sha256(path.read_bytes()).digest() == digest for path, digest in sources_before.items())
