"""Isolated QA-copy preflight, not proof that synthetic machine state can resume."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys

import pytest

TOOL = Path(__file__).resolve().parents[1] / 'tools/probe_native.py'
spec = importlib.util.spec_from_file_location('probe_resume', TOOL)
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
def frame_offset(version):
    return (12 + (m.state_layout.RESOURCE_PREFIX_SIZE if version == 12 else 0) + 8 +
            m.state_layout.CPU_SIZE + m.state_layout.RAM_SIZE + m.state_layout.SCRATCHPAD_SIZE + 16)


@pytest.fixture(params=[11, 12])
def state_version(request):
    return request.param


def sources(tmp_path, frame=41999, version=11):
    state, card = tmp_path/'source.state', tmp_path/'source.ps2'
    # Sparse preflight fixture: the native machine reader owns full validation.
    with state.open('wb') as f:
        f.write(b'PS2STATE'+struct.pack('<I',version))
        if version == 12:
            f.write(b'at1res\0\0'+bytes(m.state_layout.RESOURCE_PREFIX_SIZE-8))
        f.write(b'ee\0\0\0\0\0\0')
        f.seek(frame_offset(version)); f.write(struct.pack('<Q',frame))
        f.seek(frame_offset(version)+32); f.write(b'end\0\0\0\0\0')
    card.write_bytes(b'explicit disposable QA card')
    run = tmp_path/'owned'; run.mkdir()
    return state, card, run


def test_resume_copies_sources_and_counts_absolute_frames(tmp_path, state_version):
    state, card, run = sources(tmp_path, version=state_version)
    originals = {p:hashlib.sha256(p.read_bytes()).hexdigest() for p in (state,card)}
    r = m.prepare_qa_resume(state,card,run,48000)
    assert r['loaded_frame']==41999 and r['planned_advance_frames']==6001
    assert r['absolute_stop_frame']==48000 and not r['source_paths_passed_to_runtime']
    assert r['state_sha256']==originals[state] and r['card_sha256']==originals[card]
    assert r['state_version'] == state_version and not r['native_load_validated']
    assert not r['resource_package_verified']
    assert (run/'resume.state.ps2').read_bytes()==card.read_bytes()
    (run/'card.ps2').write_bytes(b'changed by hypothetical native QA save')
    assert (run/'resume.state.ps2').read_bytes()==card.read_bytes()
    assert all(hashlib.sha256(p.read_bytes()).hexdigest()==digest for p,digest in originals.items())


@pytest.mark.parametrize('damage',['magic','version','tag','end','short'])
def test_resume_refuses_bad_preflight_without_copies(tmp_path,damage,state_version):
    state,card,run=sources(tmp_path,version=state_version)
    ee_offset = 12 + (m.state_layout.RESOURCE_PREFIX_SIZE if state_version == 12 else 0)
    with state.open('r+b') as f:
        if damage=='short': f.truncate(12)
        else:
            at,value={'magic':(0,b'BADSTATE'),'version':(8,struct.pack('<I',10)),
                      'tag':(ee_offset,b'other\0\0\0'),'end':(frame_offset(state_version)+32,b'BADEND!!')}[damage]
            f.seek(at); f.write(value)
    with pytest.raises(ValueError): m.prepare_qa_resume(state,card,run,48000)
    assert not tuple(run.iterdir())


@pytest.mark.parametrize('stop',[1,41999])
def test_resume_refuses_nonadvancing_limit(tmp_path,stop,state_version):
    state,card,run=sources(tmp_path,version=state_version)
    with pytest.raises(ValueError,match='absolute'): m.prepare_qa_resume(state,card,run,stop)
    assert not tuple(run.iterdir())


def test_resume_refuses_existing_target_without_overwrite(tmp_path,state_version):
    state,card,run=sources(tmp_path,version=state_version)
    (run/'card.ps2').write_bytes(b'existing protected output')
    with pytest.raises(ValueError,match='overwrite'): m.prepare_qa_resume(state,card,run,48000)
    assert (run/'card.ps2').read_bytes()==b'existing protected output'
    assert not (run/'resume.state').exists()


@pytest.mark.parametrize('extra',[
    ['--resume-state','state'],['--resume-card','card'],
    ['--resume-state','state','--resume-card','card','--widescreen'],
    ['--resume-state','state','--resume-card','card','--skip-opening'],
    ['--resume-state','state','--resume-card','card','--text-package','text']])
def test_cli_refuses_missing_pair_or_cold_boot_modes_before_launch(tmp_path,monkeypatch,extra):
    monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path/'out'))
    monkeypatch.setattr(sys,'argv',[str(TOOL),'--runner','runner','--elf','elf','--disc','disc.at1layout',*extra])
    with pytest.raises(SystemExit) as e: m.main()
    assert e.value.code==2
    assert not (tmp_path/'out').exists()


@pytest.mark.parametrize('native_load', ['ok', 'missing', 'wrong'])
def test_resume_cli_uses_only_owned_copies_and_requires_native_loaded_frame(tmp_path, monkeypatch, state_version, native_load):
    """Intercepted process boundary; no game or native machine load executes."""
    import json
    import types
    state, card, run = sources(tmp_path, version=state_version)
    before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (state, card)}
    out = tmp_path/'out'; out.mkdir()
    runner, elf, disc = [tmp_path/n for n in ('runner', 'game.elf', 'disc.at1layout')]
    for p in (runner, elf, disc): p.write_bytes(b'controlled process boundary')
    monkeypatch.setenv('AGENT_OUT_DIR', str(out)); monkeypatch.setenv('AGENT_RUN_DIR', str(run))
    monkeypatch.setattr(sys, 'argv', [str(TOOL), '--runner', str(runner), '--elf', str(elf), '--disc', str(disc),
        '--frames', '42002', '--resume-state', str(state), '--resume-card', str(card)])
    def controlled_launch(command, **kwargs):
        assert str(state) not in command and str(card) not in command
        assert command[command.index('--load-state')+1] == str(run/'resume.state')
        assert command[command.index('--memcard')+1] == str(run/'card.ps2')
        assert command[command.index('--frames')+1] == '42002'
        text = '[ee] halted: frame limit reached\n[ee] stopped after 42002 frames\n'
        if native_load != 'missing': text += f'[state] loaded frame {41999 if native_load == "ok" else 41998}\n'
        kwargs['stdout'].write(text.encode())
        return types.SimpleNamespace(returncode=0)
    monkeypatch.setattr(m.subprocess, 'run', controlled_launch)
    expected = 0 if native_load == 'ok' else 2
    assert m.main() == expected
    receipt = json.loads((out/'probe-receipt.json').read_text())
    assert receipt['resume']['state_version'] == state_version
    assert receipt['resume']['observed_advance_frames'] == 3
    assert not receipt['resume']['native_load_validated']
    assert receipt['probe_exit_code'] == expected
    assert all(hashlib.sha256(p.read_bytes()).hexdigest() == digest for p, digest in before.items())
