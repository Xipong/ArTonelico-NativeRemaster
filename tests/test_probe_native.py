import importlib.util
from pathlib import Path
import pytest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('probe_native', ROOT / 'tools' / 'probe_native.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


@pytest.mark.parametrize('text', [
    '[ee] halted: missing code at 0x0044C298 (ra 0x00100224)\n[ee] stopped after 0 frames, 1451225 cycles: missing code',
    '[sys] unhandled syscall 123\n[ee] stopped after 20 frames',
    'unrelated output',
])
def test_zero_from_runner_does_not_hide_failed_execution(text):
    assert module.execution_code(0, False, text) == 2


def test_frame_limit_is_an_execution_boundary_not_gameplay_acceptance():
    text = '[ee] halted: frame limit reached\n[ee] stopped after 600 frames, 2956005730 cycles: frame limit reached'
    assert module.execution_code(0, False, text) == 0


def test_timeouts_and_native_crash_codes_are_preserved():
    assert module.execution_code(None, True, '') == 124
    assert module.execution_code(-11, False, '') == -11
    assert module.execution_code(5, False, '') == 5


@pytest.mark.parametrize('iso_only',[False,True])
def test_archive_retains_each_observed_frame(tmp_path, monkeypatch,iso_only):
    import io
    import json
    import sys
    import types
    import zipfile
    from PIL import Image

    out = tmp_path / 'out'
    out.mkdir()
    runner, elf, disc = (tmp_path / name for name in ['runner', 'game.elf', 'game.iso'])
    for path in [runner, elf, disc]:
        path.write_bytes(b'owned test fixture')
    monkeypatch.setenv('AGENT_OUT_DIR', str(out))
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setattr(sys, 'argv', ['probe_native', '--runner', str(runner), '--elf', str(elf),
                                    '--disc', str(disc), '--frames', '600'])
    if iso_only:sys.argv+=['--iso-only']

    def run_fixture(command, **kwargs):
        if iso_only:
            assert command[1]=='--disc' and str(elf) not in command
        else:
            assert command[1]==str(elf)
        shots = Path(command[command.index('--frames-dir') + 1])
        Image.new('RGB', (8, 6), 'red').save(shots / 'frame_00300.ppm')
        Image.new('RGB', (8, 6), 'blue').save(shots / 'frame_00600.ppm')
        kwargs['stdout'].write(b'[ee] halted: frame limit reached\n[ee] stopped after 600 frames\n')
        return types.SimpleNamespace(returncode=0)

    monkeypatch.setattr(module.subprocess, 'run', run_fixture)
    assert module.main() == 0
    with zipfile.ZipFile(out / 'probe-evidence.zip') as archive:
        images = [name for name in archive.namelist() if name.endswith('.png')]
        assert len(images) == 2, 'intermediate visual evidence must survive storage cleanup'
        receipt = json.loads(archive.read('probe-receipt.json'))
        assert len(receipt['captures']) == 2
        for capture, expected in zip(receipt['captures'], [(255, 0, 0), (0, 0, 255)]):
            image = Image.open(io.BytesIO(archive.read(capture['image'])))
            assert image.getpixel((0, 0)) == expected


@pytest.mark.parametrize('outcome,expected', [('ok', 0), ('native-crash', 5), ('no-image', 2),
                                             ('wrong-frame-count', 2), ('launch-failure', 1),
                                             ('text-ok', 0), ('text-no-glyph', 2),
                                             ('text-refused', 2), ('text-observe', 0),
                                             ('text-ui-ok',0),('text-ui-no-draw',2),('text-ui-refused',2)])
def test_external_gs_uses_private_native_window_and_real_capture_contract(tmp_path, monkeypatch, outcome, expected):
    import json
    import sys
    import types
    from PIL import Image

    out, bundle = tmp_path / 'out', tmp_path / 'gs'
    out.mkdir()
    (bundle / 'resources/shaders').mkdir(parents=True)
    (bundle / 'pcsx2gs.dll').write_bytes(b'fake DLL boundary, not graphics')
    runner, elf, disc = (tmp_path / name for name in ['runner.exe', 'game.elf', 'game.iso'])
    for path in [runner, elf, disc]:
        path.write_bytes(b'owned fixture')
    monkeypatch.setenv('AGENT_OUT_DIR', str(out))
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setattr(sys, 'argv', ['probe_native', '--runner', str(runner), '--elf', str(elf),
                                    '--disc', str(disc), '--frames', '600', '--gs-bundle', str(bundle),
                                    '--resolution', '1280x800', '--scale', '2'])
    if outcome.startswith('text-'):
        package = tmp_path / 'smoke.at1ru'
        package.write_bytes(b'owned package I/O fixture, not native payload')
        sys.argv += ['--text-package', str(package), '--text-source', str(tmp_path), '--require-text']
        if outcome == 'text-observe':
            sys.argv += ['--text-mode', 'observe']
        if outcome.startswith('text-ui-'):
            ui_package=tmp_path/'basic-ui.at1ui';ui_package.write_bytes(b'owned UI I/O fixture')
            sys.argv += ['--ui-text-package',str(ui_package),'--require-ui']
    monkeypatch.setattr(module.subprocess, 'check_output', lambda cmd, **kw: cmd[-1] + '\n')

    def run_fixture(command, **kwargs):
        assert command[0].endswith('powershell.exe')
        config = json.loads(Path(command[-1]).read_text(encoding='utf-8'))
        assert '--window' in config['command_line']
        assert '--frames-dir' not in config['command_line']
        env = config['environment']
        assert env['PS2_GS_BACKEND'] == 'pcsx2' and env['PS2_EE_LIVE'] == '0'
        assert env['PS2_WINDOW_WIDTH'] == '1280' and env['PS2_WINDOW_HEIGHT'] == '800'
        assert env['PS2_SCALE'] == '2' and env['SDL_AUDIODRIVER'] == 'dummy'
        if outcome == 'launch-failure':
            kwargs['stdout'].write(b'failed CreateProcessW\n')
            return types.SimpleNamespace(returncode=1)
        frames = 599 if outcome == 'wrong-frame-count' else 600
        log_text = f'[ee] halted: frame limit reached\n[ee] stopped after {frames} frames\n'
        if outcome.startswith('text-'):
            assert env['PS2_AT1_TEXT_PACKAGE'] == str(package)
            assert env['PS2_AT1_TEXT_PROPORTIONAL'] == '1'
            assert env['PS2_AT1_TEXT_MODE'] == ('observe' if outcome == 'text-observe' else 'present')
            assert Path(env['PS2_AT1_TEXT_FONT']).is_file()
            glyphs = 0 if outcome in ('text-no-glyph', 'text-observe') else 16
            substitutions = 0 if outcome == 'text-observe' else 1
            refusals = int(outcome == 'text-refused')
            log_text += f'[at1-text] parser_entries=2 source_matches=1 substitutions={substitutions} dialogues=1 glyphs={glyphs} refusals={refusals} heap=0x00100000 proportional=1\n'
            if outcome.startswith('text-ui-'):
                assert env['PS2_AT1_UI_PACKAGE']==str(ui_package)
                draws=0 if outcome=='text-ui-no-draw' else 3
                log_text+=f'[at1-ui] targets=263 unique_seen=2 matched=4 measure=2 draw={draws} metrics=12 refusals={int(outcome=="text-ui-refused")} templates=1 published=00e00000 active_scopes=0\n'
        Path(config['log']).write_text(log_text)
        if outcome != 'no-image':
            Image.new('RGB', (16, 12), 'green').save(env['PS2_PCSX2_GS_SNAPSHOT'])
        launch = {'pid': 123, 'child_exit_code': 5 if outcome == 'native-crash' else 0,
                  'timed_out': False, 'desktop': 'WinSta0\\owned-fixture'}
        kwargs['stdout'].write((json.dumps(launch) + '\n').encode())
        return types.SimpleNamespace(returncode=int(outcome == 'native-crash'))

    monkeypatch.setattr(module.subprocess, 'run', run_fixture)
    assert module.main() == expected
    receipt = json.loads((out / 'probe-receipt.json').read_text())
    assert receipt['probe_exit_code'] == expected
    if outcome.startswith('text-'):
        assert receipt['native_text']['statistics']['source_matches'] == 1
        assert receipt['native_text']['statistics']['refusals'] == int(outcome == 'text-refused')
    if outcome.startswith('text-ui-'):
        assert receipt['native_ui']['package']==str(ui_package)
        assert receipt['native_ui']['statistics']['metrics']==12
    assert 'actual-external-GS' in receipt['external_gs']['capture_domain']
    if outcome == 'ok':
        assert receipt['observed_frames'] == 600
        assert receipt['external_gs']['private_launch']['pid'] == 123
        assert receipt['captures'][0]['size'] == [16, 12]


@pytest.mark.parametrize('with_pack', [False, True])
@pytest.mark.parametrize('bundled_text', [False, True])
def test_native_hd_path_routes_to_own_renderer_without_external_gs(tmp_path, monkeypatch, with_pack, bundled_text):
    import json
    import sys
    import types
    from PIL import Image

    out=tmp_path/'out';out.mkdir()
    runner,elf,disc=(tmp_path/n for n in ('runner.exe','game.elf','disc.AT1PAK' if bundled_text else 'game.iso'))
    for path in (runner,elf,disc):path.write_bytes(b'owned route fixture; not game')
    pack=tmp_path/'HD pack/SLUS-21445/replacements';pack.mkdir(parents=True)
    monkeypatch.setenv('AGENT_OUT_DIR',str(out));monkeypatch.setenv('AGENT_RUN_DIR',str(tmp_path))
    args=['probe_native','--runner',str(runner),'--elf',str(elf),'--disc',str(disc),
          '--frames','600','--native-window','--scale','2']
    if with_pack:args+=['--textures',str(pack)]
    if bundled_text:
        package=tmp_path/'opening.at1ru';package.write_bytes(b'owned routing fixture, not native payload')
        ui=tmp_path/'basic-ui.at1ui';ui.write_bytes(b'owned routing fixture, not native payload')
        args+=['--text-package',str(package),'--ui-text-package',str(ui),'--require-text','--require-ui']
    monkeypatch.setattr(sys,'argv',args)
    monkeypatch.setattr(module.subprocess,'check_output',lambda cmd,**kw:cmd[-1]+'\n')
    def launch(command,**kwargs):
        config=json.loads(Path(command[-1]).read_text());env=config['environment']
        assert env['PS2_GS']=='gpu' and env['PS2_GS_BACKEND']==''
        assert env['PS2_NATIVE_TEXTURES']==(str(pack) if with_pack else '')
        assert 'PS2_PCSX2_GS_DLL' not in env
        text='[window] presenting through WebGPU\n[native-hd] draws=0\n[ee] halted: frame limit reached\n[ee] stopped after 600 frames\n'
        if bundled_text:
            assert env['PS2_AT1_TEXT_SOURCE']=='' and env['PS2_AT1_TEXT_PACKAGE']==str(package)
            assert env['PS2_AT1_UI_PACKAGE']==str(ui)
            text+='[at1-text] parser_entries=2 source_matches=1 substitutions=1 dialogues=1 glyphs=16 refusals=0 heap=0x00100000 proportional=1\n'
            text+='[at1-ui] targets=263 unique_seen=2 matched=4 measure=2 draw=3 metrics=12 refusals=0 templates=1 published=00e00000 active_scopes=0\n'
        Path(config['log']).write_text(text)
        Image.new('RGB',(16,12),'green').save(env['PS2_NATIVE_SNAPSHOT'])
        kwargs['stdout'].write((json.dumps({'pid':123,'child_exit_code':0,'timed_out':False})+'\n').encode())
        return types.SimpleNamespace(returncode=0)
    monkeypatch.setattr(module.subprocess,'run',launch)
    assert module.main()==0
    receipt=json.loads((out/'probe-receipt.json').read_text())
    assert receipt['native_renderer']['textures']==(str(pack) if with_pack else None)
    assert receipt['native_renderer']['hd_summary_lines']==['[native-hd] draws=0']
    assert 'external_gs' not in receipt


@pytest.mark.parametrize('disc_name', ['game.iso', 'unrelated.pak'])
def test_legacy_direct_elf_ru_still_requires_explicit_source(tmp_path,monkeypatch,disc_name):
    import sys
    monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path))
    monkeypatch.setattr(sys,'argv',['probe_native','--runner','unused','--elf','game.elf',
        '--disc',disc_name,'--text-package','unused.at1ru'])
    with pytest.raises(SystemExit) as error:module.main()
    assert error.value.code==2

