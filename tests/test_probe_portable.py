import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import pytest
TOOLS=Path(__file__).resolve().parents[1]/'tools'
sys.path.insert(0,str(TOOLS))
spec=importlib.util.spec_from_file_location('probe_portable',TOOLS/'probe_portable.py')
module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
import program_image
from at1_iso_root import ELF_SHA256

BASE='[ee] halted: frame limit reached\n[ee] stopped after 1200 frames\n[pace] 1077 new pictures; held 0 times (pace: off)\n'
NATIVE='[gpu] graphics API: Vulkan 1.4\n[window] presenting through the native Vulkan renderer\n'


def test_only_current_component_mount_counts_as_player_evidence():
    current = '[disc] C:/data/disc.at1layout: 118 installed files'
    old = current + ', 240 compatibility sectors'
    assert module.mounted_from(current + '\r\n', 'C:/data')
    assert not module.mounted_from(old, 'C:/data')
    assert not module.mounted_from(current + '\n' + old, 'C:/data')


def test_dry_run_requires_the_selected_program_and_original_identity():
    plan = {'source_kind': 'game-data', 'program_image': r'C:\Data\system\memory.at1data',
            'disc_layout': r'C:\Data\disc.at1layout', 'elf_sha256': ELF_SHA256}
    assert module.planned_files_match(plan, 'c:/data')
    assert not module.planned_files_match(dict(plan, elf_sha256='0'*64), 'c:/data')
    assert not module.planned_files_match(dict(plan, program_image='C:/other/' + program_image.MEMORY), 'c:/data')
    del plan['program_image']
    assert not module.planned_files_match(dict(plan, boot_elf='C:/Data/boot.elf'), 'c:/data')


@pytest.mark.parametrize('stdout,stderr,retried', [
    ('', '<3>WSL ERROR: UtilAcceptVsock:273: accept4 failed 110\n', True),
    ('{"ok":false}', '<3>WSL ERROR: UtilAcceptVsock:273: accept4 failed 110\n', False),
    ('', 'native argument error', False),
])
def test_wsl_retry_is_confined_to_interop_failure_at_dry_run(monkeypatch,stdout,stderr,retried):
    monkeypatch.setenv('WSL_INTEROP','/run/WSL/1_interop')
    monkeypatch.setattr(Path,'is_file',lambda p: p==Path('/init'))
    calls=[]
    def run(argv, **options):
        calls.append(argv)
        return (subprocess.CompletedProcess(argv,1,stdout,stderr) if len(calls)==1
                else subprocess.CompletedProcess(argv,0,'{"ok":true}',''))
    monkeypatch.setattr(module.subprocess,'run',run)
    launcher=Path('/qa/PC player/ArTonelico.exe')
    result=module.launcher_dry_run(launcher,['--game-data',r'C:\可移植版\game-data'])
    assert calls[0]==[str(launcher),'--game-data',r'C:\可移植版\game-data','--dry-run']
    assert calls[1:]==([['/init',str(launcher),*calls[0]]] if retried else [])
    assert result.returncode==(0 if retried else 1)


@pytest.mark.parametrize('interop', [True, False])
def test_packaged_pe_without_posix_exec_bit_keeps_dry_run(monkeypatch, interop):
    monkeypatch.delenv('WSL_INTEROP', raising=False)
    monkeypatch.setattr(module.os, 'uname', lambda: type('Uname', (), {
        'release': '6.6.114-microsoft-standard-WSL2' if interop else '6.6.114'})(), raising=False)
    monkeypatch.setattr(Path, 'is_file', lambda p: p == Path('/init'))
    calls = []
    launcher = Path('/qa/PC player/ArTonelico.exe')

    def run(argv, **options):
        calls.append(argv)
        if len(calls) == 1:
            raise PermissionError('no POSIX execute bit')
        return subprocess.CompletedProcess(argv, 0, '{"ok":true,"launched":false}', '')

    monkeypatch.setattr(module.subprocess, 'run', run)
    if interop:
        assert json.loads(module.launcher_dry_run(launcher, []).stdout)['launched'] is False
        assert calls == [[str(launcher), '--dry-run'], ['/init', str(launcher), str(launcher), '--dry-run']]
    else:
        with pytest.raises(PermissionError):
            module.launcher_dry_run(launcher, [])
        assert calls == [[str(launcher), '--dry-run']]


def install_program_files(data):
    for name in program_image.PATHS:
        (data / name).parent.mkdir(parents=True, exist_ok=True)
        (data / name).write_bytes(b'fixture')


def test_probe_rejects_incomplete_installed_game_before_launch(tmp_path):
    install = tmp_path / 'installed player'
    data = install / 'game-data'
    data.mkdir(parents=True)
    out = tmp_path / 'out'
    run = tmp_path / 'run'
    out.mkdir()
    run.mkdir()
    for name in ('boot.elf', 'manifest.json'):
        (data / name).touch()
    args = [sys.executable, '-B', TOOLS / 'probe_portable.py', '--root', install]
    env = dict(os.environ, AGENT_RUN_DIR=str(run), AGENT_OUT_DIR=str(out))
    missing = subprocess.run(args, env=env, capture_output=True, text=True)
    assert missing.returncode != 0 and program_image.MEMORY in missing.stderr
    (data / 'boot.elf').unlink()
    install_program_files(data)
    missing = subprocess.run(args, env=env, capture_output=True, text=True)
    assert missing.returncode != 0 and 'disc.at1layout' in missing.stderr
    (data / 'disc.at1layout').touch()
    bank = data / program_image.PATHS[-1]
    bank.unlink()
    with pytest.raises(ValueError, match=bank.name):
        module.boot_source(install)
    bank.touch()
    missing = subprocess.run(args, env=env, capture_output=True, text=True)
    assert missing.returncode != 0 and 'ArTonelico.exe' in missing.stderr
    assert not list(run.iterdir()) and not list(out.iterdir())


@pytest.fixture
def public_probe(tmp_path, monkeypatch):
    """Run the real probe against an owned launcher/log boundary, without a game."""
    root = tmp_path/'player'
    source = root/'game-data'
    source.mkdir(parents=True)
    install_program_files(source)
    for name in ('disc.at1layout', 'manifest.json'):
        (source/name).write_bytes(b'fixture')
    (root/'ArTonelico.exe').write_bytes(b'fixture')
    run = tmp_path/'run'
    out = run/'out'
    out.mkdir(parents=True)
    data = run/'isolated-user-data'
    monkeypatch.setenv('AGENT_RUN_DIR', str(run))
    monkeypatch.setenv('AGENT_OUT_DIR', str(out))
    powershell = tmp_path/'Windows tools/powershell.exe'
    powershell.parent.mkdir()
    powershell.write_bytes(b'fixture')
    monkeypatch.setenv('AT1_WINDOWS_POWERSHELL', str(powershell))
    monkeypatch.setattr(module, 'winpath', lambda path: str(path.resolve()))

    def check_output(command, **kwargs):
        assert command[:2] == ['wslpath', '-u']
        return command[2]+'\n'
    monkeypatch.setattr(module.subprocess, 'check_output', check_output)

    def execute(*arguments, translated=False, newline='\n', extra_log='', snapshot=b'P6\n1 1\n255\n\x00\x00\x00',
                dry_run_args=None):
        plan = {'ok':True, 'launched':False, 'source_kind':'game-data',
                'program_image':str(source/program_image.MEMORY), 'disc_layout':str(source/'disc.at1layout'),
                'elf_sha256': ELF_SHA256,
                'environment': {'PS2_AT1_TEXT_PACKAGE':str(root/'opening.at1ru')} if translated else {}}

        def launch(command, **kwargs):
            if '--dry-run' in command:
                if dry_run_args is not None:
                    dry_run_args.extend(command[1:-1])
                return subprocess.CompletedProcess(command, 0, json.dumps(plan), '')
            assert command[0] == str(powershell)
            log = data/'logs/launcher-41-1.log'
            log.parent.mkdir()
            config = json.loads(Path(command[command.index('-Config') + 1]).read_text(encoding='utf-8'))
            frame_arg = re.search(r' --frames (\d+)(?: |$)', config['command_line'])
            assert frame_arg is not None
            stop = frame_arg[1]
            text = (BASE.replace('stopped after 1200 frames', f'stopped after {stop} frames')
                    +NATIVE+
                    '[window-stats] ee=1200 presents=600 failed=600 capped=600\n'
                    '[gpu] presenting with Fifo (the surface offers Fifo, Immediate), frame latency 2\n'
                    f'[disc] {source}/disc.at1layout: 118 installed files\n')
            if translated:
                text += ('[at1-text] configured source-bound mode=present\n'
                         '[at1-ui] targets=264 unique_seen=3 draw=3 metrics=12 refusals=0\n')
            # Keep the real read_native_log byte decoding and report validation.
            log.write_bytes((text + extra_log).replace('\n', newline).encode('utf-8'))
            (data/'closing.ppm').write_bytes(snapshot)
            public = dict(plan, launched=True, child_exit_code=0, log=str(log))
            (out/'launcher.log').write_text(json.dumps(public)+'\n', encoding='utf-8')
            kwargs['stdout'].write(json.dumps({'pid':41, 'child_exit_code':0, 'timed_out':False}).encode())
            return subprocess.CompletedProcess(command, 0)

        monkeypatch.setattr(module.subprocess, 'run', launch)
        monkeypatch.setattr(sys, 'argv', ['probe_portable.py', '--root', str(root), *arguments])
        code = module.main()
        report = json.loads((out/'public-probe.json').read_text(encoding='utf-8'))
        assert report['exit_code'] == code
        assert (out/'public-probe.zip').is_file()
        return code, report

    return execute


@pytest.mark.parametrize('name', ['AGENT_RUN_DIR', 'AGENT_OUT_DIR'])
@pytest.mark.parametrize('missing', [True, False])
def test_probe_requires_explicit_existing_work_directories(public_probe, monkeypatch, capsys, tmp_path, name, missing):
    run = Path(module.os.environ['AGENT_RUN_DIR'])
    if missing:
        monkeypatch.delenv(name)
    else:
        monkeypatch.setenv(name, str(tmp_path/'absent'))
    with pytest.raises(SystemExit) as error:
        public_probe()
    assert error.value.code == 2
    assert f'{name} must name an existing directory' in capsys.readouterr().err
    assert not (run/'isolated-user-data').exists()


def test_probe_rejects_missing_powershell_before_launch(public_probe, monkeypatch, capsys, tmp_path):
    monkeypatch.setenv('AT1_WINDOWS_POWERSHELL', str(tmp_path/'absent.exe'))
    with pytest.raises(SystemExit) as error:
        public_probe()
    assert error.value.code == 2
    assert 'AT1_WINDOWS_POWERSHELL' in capsys.readouterr().err
    assert not (Path(module.os.environ['AGENT_RUN_DIR'])/'isolated-user-data').exists()


@pytest.mark.parametrize('fault', [
    '[gpu] terminal surface present failure: refusing further native GPU work',
    '[ee] session aborted: Unterminated authored stage roster',
])
def test_terminal_runtime_failure_invalidates_otherwise_successful_run(public_probe, fault):
    code, report = public_probe(extra_log=fault + '\n')
    assert code == 2 and report['native_failure_lines'] == [fault]
    assert report['capture'] and report['evidence_error'] is None


def test_teardown_notification_alone_is_not_a_terminal_failure(public_probe):
    notice = '[gpu] device lost reason=2: Device was destroyed.'
    code, report = public_probe(extra_log=notice + '\n')
    assert code == 0 and report['native_failure_lines'] == [notice]


def test_corrupt_snapshot_returns_failed_receipt_instead_of_aborting(public_probe):
    code, report = public_probe(snapshot=b'P6\n4 4\n255\nshort')
    assert code == 2 and report['capture'] is None and report['evidence_error']


def test_public_probe_can_follow_campaign_past_first_battle(public_probe):
    code, report = public_probe('--route', '--frames', '60000', '--timeout', '1050')
    assert code == 0
    assert report['observed_frames'] == 60000
    assert report['boot_source']['elf_sha256'] == ELF_SHA256
    assert Path(report['boot_source']['program_image']) == Path(report['boot_source']['path']) / program_image.MEMORY


@pytest.mark.parametrize('args', [('--frames', '40100'), ('--route', '--frames', '60001')])
def test_campaign_limits_do_not_extend_ordinary_or_unbounded_probes(public_probe, args):
    with pytest.raises(SystemExit) as error:
        public_probe(*args)
    assert error.value.code == 2


@pytest.mark.parametrize('args', [('--gpu-backend', 'vulkan'), ('--non-interactive',), ('--qa-gpu-backend', 'vulkan'),
                                  ('--qa-fmv-whole',), ('--qa-fmv-original',), ('--qa-native-encounter-only',)])
def test_probe_rejects_removed_flags_before_preparing_launch(public_probe, capsys, args):
    with pytest.raises(SystemExit) as error:
        public_probe(*args)
    assert error.value.code == 2
    assert f'unrecognized arguments: {args[0]}' in capsys.readouterr().err
    assert not (Path(module.os.environ['AGENT_RUN_DIR'])/'isolated-user-data').exists()


@pytest.mark.parametrize('log_backend,actual,frames,expected_code', [
    ('Vulkan 1.3', 'vulkan', 60000, 0),
    ('Vulkan 1.4', 'vulkan', 60000, 0),
    ('Vulkan', 'vulkan', 36000, 0),
    ('Direct3D 12', None, 600, 2),
    ('', None, 600, 2),
])
def test_probe_checks_native_vulkan_and_forwards_frame_limit(
        public_probe, log_backend, actual, frames, expected_code):
    dry_run = []
    args = ('--route', '--frames', str(frames))
    code, report = public_probe(*args, extra_log=f'[gpu] graphics API: {log_backend}\n', dry_run_args=dry_run)
    assert code == expected_code
    assert report['gpu_backend'] == {'requested':'vulkan', 'actual':actual}
    assert report['observed_frames'] == frames
    ix = dry_run.index('--frames')
    assert dry_run[ix+1] == str(frames)
    assert not {'--gpu-backend', '--non-interactive', '--qa-gpu-backend', '--qa-fmv-whole'} & set(dry_run)
    cfg = Path(module.os.environ['AGENT_OUT_DIR'])/'private-launch.json'
    launch = json.loads(cfg.read_text(encoding='utf-8'))
    assert launch['command_line'].startswith(subprocess.list2cmdline([launch['executable'], *dry_run])+' ')


@pytest.mark.parametrize('newline', ['\n', '\r\n'])
def test_public_probe_reads_requested_surface_from_owned_windows_log(public_probe, newline):
    code, report = public_probe('--present-mode', 'fifo', '--frame-latency', '2', newline=newline)
    assert code == 0
    assert report['surface_presentation'] == {
        'requested_mode':'fifo', 'actual_mode':'Fifo',
        'requested_latency_hint':2, 'actual_latency_hint':'2'}


@pytest.mark.parametrize('requested,translated,expected_code,expected_language', [
    (None, True, 0, 'ru-opening'),
    (None, False, 0, 'japanese'),
    ('ru-opening', True, 0, 'ru-opening'),
    ('japanese', False, 0, 'japanese'),
    ('japanese', True, 2, 'japanese'),
    ('ru-opening', False, 2, 'ru-opening'),
])
def test_public_probe_uses_configured_language_and_checks_explicit_override(
        public_probe, requested, translated, expected_code, expected_language):
    args = ('--language', requested) if requested else ()
    code, report = public_probe(*args, translated=translated)
    assert code == expected_code
    assert report['language'] == expected_language


def test_process_cost_probe_omits_per_refresh_diagnostics_and_gpu_readback(public_probe):
    audio = '[audio] default output speakers (wasapi); callback PCM16 stereo 48000 Hz\n'
    code, report = public_probe('--real-audio', '--present-mode', 'fifo', '--pipeline-timing', 'cpu',
                                extra_log=audio)
    assert code == 0
    assert report['capture'] is None and report['frame_timing'] is None
    cfg = json.loads((Path(module.os.environ['AGENT_OUT_DIR']) / 'private-launch.json').read_text())
    assert cfg['environment']['AT1_SOURCE_ACK_ROUTE'] == '1'
    assert cfg['environment']['AT1_VK_QUEUE_TIMING'] == '0'
    assert 'AT1_VISUAL_TIMING' not in cfg['environment']
    assert '--frame-timing' not in cfg['command_line'] and '--snapshot' not in cfg['command_line']
