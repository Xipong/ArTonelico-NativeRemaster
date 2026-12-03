import importlib.util
import json
from pathlib import Path
import re
import subprocess
import sys
import pytest
TOOLS=Path(__file__).resolve().parents[1]/'tools'
sys.path.insert(0,str(TOOLS))
spec=importlib.util.spec_from_file_location('probe_portable',TOOLS/'probe_portable.py')
module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)

BASE='[ee] halted: frame limit reached\n[ee] stopped after 1200 frames\n[pace] 1077 new pictures; held 0 times (pace: off)\n'
NATIVE='[window] presenting through the native HAL renderer\n'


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
        'release': '6.6.114-microsoft-standard-WSL2' if interop else '6.6.114'})())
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


def test_receipt_keeps_device_loss_separate_from_capture_failure():
    startup = '[gpu] adapter request failed (3): Validation Error\n'
    fault = ('Error in at1HalTextureRelease: Validation Error\n\n'
             'Caused by:\n  Parent device is lost\n\n'
             'stack backtrace:\n  13: 0x1 - at1HalTextureRelease\n')
    assert module.native_failure_lines(startup + BASE) == []
    assert module.native_failure_lines(startup + fault) == [
        'Error in at1HalTextureRelease: Validation Error', 'Parent device is lost']
    assert module.native_failure_lines('Error in at1HalSubmit: Validation Error\r\n'
                                       '  Not enough memory left.\r\n')[-1] == 'Not enough memory left.'
    terminal = '[gpu] terminal surface present failure: route=retained frame=39645 status=2; refusing further native GPU work'
    assert module.native_failure_lines(terminal + '\n') == [terminal]


def test_failed_native_timing_keeps_bounded_raw_evidence(tmp_path):
    source, saved = tmp_path / 'game.txt', tmp_path / 'frame-timing.txt'
    prefix = b'frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n2 16.7 3.0 1.0 1.0 100 0 20\n'
    truncated = prefix + b'3 15.0 3.0 '
    source.write_bytes(truncated)
    generated = []
    with pytest.raises(ValueError, match='incomplete frame row'):
        module.retain_frame_timing(source, saved, 3, generated)
    assert generated == [saved.name] and saved.read_bytes() == truncated
    source.write_bytes(prefix)
    assert module.retain_frame_timing(source, saved, 3, []) == dict(first_frame=2, last_frame=2, samples=1)
    source.write_bytes(prefix + b'x' * 1024)
    with pytest.raises(ValueError, match='oversized frame log'):
        module.retain_frame_timing(source, saved, 3, [])
    assert saved.read_bytes() == prefix


@pytest.mark.parametrize('log,expected',[
    ('[at1-story] nemo-arrival source=Event/44.evd:dialogue/0 status=published\r\n',True),
    ('[at1-story] nemo-arrival source=Event/44.evd:dialogue/0 status=queued\n',False),
    ('[at1-story] nemo-arrival source=Event/44.evd:dialogue/1 status=published\n',False),
    ('[at1-text] parsed Event/44.evd\n',False),
])
def test_nemo_requires_exact_guest_text_publication(log,expected):
    assert module.nemo_arrival_seen(BASE+log) is expected
    assert not module.nemo_arrival_seen(log*2)

@pytest.mark.parametrize('environment,text,expected',[
    ({},'',True),
    ({'PS2_AT1_TEXTURE_LOCALE_ROOT':'C:\\qa\\localization\\ru-opening\\textures'},
     '[native-hd] indexed=8 hd=0 locale=8 budget=67108864 bytes (no preload)\n',True),
    ({},'[native-hd] indexed=4807 hd=4807 locale=0 budget=67108864\n',False),
    ({},'[native-hd] indexed=4807 budget=67108864\n',False),
    ({},'[native-hd] indexed=broken\n',False),
    ({},'[hd-texture] loaded external replacement\n',False),
    ({'PS2_NATIVE_TEXTURES':'C:\\external'},'',False),
])
def test_no_hd_acceptance_distinguishes_localized_ui_from_external_pack(environment,text,expected):
    assert module.external_hd_disabled({'environment':environment},text) is expected

def test_self_contained_probe_chooses_bundled_game_data_without_an_iso(tmp_path):
    data=tmp_path/'game-data';data.mkdir()
    for name in ('boot.elf','disc.at1layout','manifest.json'):(data/name).write_bytes(b'fixture')
    assert module.boot_source(tmp_path)==data.resolve()
    assert not tuple(tmp_path.glob('*.iso'))
    assert module.source_plan_matches({'source_kind':'game-data'})
    assert not module.source_plan_matches({})
    assert not module.source_plan_matches({'source_kind':'iso'})


def test_bundled_launch_requires_default_discovery_and_actual_mount(monkeypatch):
    root=r'C:\PC Install\game-data'
    monkeypatch.setattr(module,'winpath',lambda path:root)
    assert module.installed_source_args(None)==[]
    assert module.installed_source_args(Path('external'))==['--game-data',root]
    plan={'source_kind':'game-data','disc_layout':root+r'\disc.at1layout','boot_elf':root+r'\boot.elf'}
    assert module.planned_files_match(plan,root)
    for key in ('boot_elf','disc_layout'):
        assert not module.planned_files_match(dict(plan,**{key:plan[key].replace('PC Install','Other')}),root)
    mount='[disc] '+plan['disc_layout']+': 118 installed files, 1847248 compatibility sectors\n'
    assert module.mounted_from(mount,root)
    assert not module.mounted_from('',root)
    assert not module.mounted_from(mount+mount.replace('PC Install','Other'),root)


def test_missing_bundled_data_does_not_discover_or_fall_back_to_an_iso(tmp_path):
    iso=tmp_path/'old.iso';iso.write_bytes(b'fixture')
    with pytest.raises(ValueError,match='no ISO fallback'):module.boot_source(tmp_path)
    with pytest.raises(ValueError,match='game-data directory required'):module.boot_source(tmp_path,iso)


def test_fresh_save_needs_valid_backing_and_matching_runtime_mount(tmp_path):
    card = tmp_path / 'card.ps2'
    win = r'C:\New Player\user-data\card.ps2'
    made = f'[mc] created an empty formatted PC card: {win}\r\n'
    mount = f'[mc] card in slot 1: {win}\r\n'
    assert not module.first_save_ready(card, win, made + mount)
    with card.open('wb') as f:
        f.truncate(16384 * 528)
    assert not module.first_save_ready(card, win, made + mount)
    with card.open('r+b') as f:
        f.write(b'Sony PS2 Memory Card Format 1.2.0.0')
    assert module.first_save_ready(card, win, made + mount)
    for log in (made, mount, made + mount.replace('New Player', 'Old Player'),
                made + mount.replace('card.ps2', 'card.ps2 (new, unformatted)')):
        assert not module.first_save_ready(card, win, log)


def test_bundled_probe_requires_layout_not_pak(tmp_path):
    data=tmp_path/'game-data';data.mkdir()
    (data/'boot.elf').write_bytes(b'fixture')
    (data/'disc.at1pak').write_bytes(b'fixture')
    with pytest.raises(ValueError,match='disc.at1layout'):module.boot_source(tmp_path)


def test_picture_cadence_disabled_does_not_mean_clock_limiter_disabled():
    assert module.accepted({'child_exit_code':0,'timed_out':False}, {'ok':True,'launched':True,'child_exit_code':0},BASE+NATIVE,1200,True,0)


@pytest.mark.parametrize('stats,expected',[
 ('',False),
 ('[window-stats] ee=1200 presents=1 failed=1199 capped=0',False),
 ('[window-stats] ee=1200 presents=600 failed=600 capped=600 intervals=599 interval_total_ms=19966.667',True),
 ('[window-stats] ee=1200 presents=100 failed=1100 capped=0',False),
])
def test_bundled_native_run_requires_actual_presents_not_only_initial_backend_marker(stats,expected):
    text=BASE+NATIVE+stats+'\n'
    assert module.accepted({'child_exit_code':0,'timed_out':False},
        {'ok':True,'launched':True,'child_exit_code':0},text,1200,True,0,
        presentation_required=True) is expected


def test_presentation_percentile_key_is_preserved_not_truncated_to_suffix():
    text='[window-stats] ee=600 presents=297 intervals=296 interval_total_ms=298194.548 p95_ms=1009.668 max_ms=1011.129 median_ms=1007.25 p99_ms=1010.4 recent_intervals=240\n'
    assert module.presentation_statistics(text)=={
        'ee':600,'presents':297,'intervals':296,'interval_total_ms':298194.548,
        'p95_ms':1009.668,'max_ms':1011.129,'median_ms':1007.25,
        'p99_ms':1010.4,'recent_intervals':240}


def test_deadline_stats_do_not_replace_completed_present_statistics():
    base='[window-stats] ee=600 presents=1370 p99_ms=8.444\n'
    row='[present-deadline] recent_slots=240 late_p95_ms=0.105 late_p99_ms=0.752 resyncs=2\n'
    assert module.presentation_deadline(base) is None  # earlier EXEs
    assert module.presentation_deadline(base+row)==dict(recent_slots=240,late_p95_ms=.105,late_p99_ms=.752,resyncs=2)
    assert module.presentation_statistics(base+row)==module.presentation_statistics(base)
    assert module.presentation_deadline(base+row.replace('240','241')) is None
    assert module.presentation_deadline(base+row.replace('0.105','1.105')) is None

@pytest.mark.parametrize('backend,expected',[
    ('the native HAL renderer', True), ('the native WebGPU renderer', False),
    ('WebGPU', False), ('SDL', False), ('standalone PCSX2 GS', False)])
def test_native_public_entrypoint_must_execute_native_gpu_owner(backend,expected):
    assert module.accepted({'child_exit_code':0,'timed_out':False}, {'ok':True,'launched':True,'child_exit_code':0},
                          BASE+f'[window] presenting through {backend}\n',1200,True,0) is expected


@pytest.mark.parametrize('extra', ['[pace] PS2_NO_LIMIT is set: the game runs with no speed limit\n',
 '[ee] halted: missing code\n','[sys] unhandled syscall\n','[at1-text] configured V2\n'])
def test_production_limits_and_failed_native_execution_are_not_hidden(extra):
    assert not module.accepted({'child_exit_code':0,'timed_out':False}, {'ok':True,'launched':True,'child_exit_code':0},BASE+NATIVE+extra,1200,True,0)

@pytest.mark.parametrize('frames,image,transport,private,public',[
 (1199,True,0,{'child_exit_code':0},{'ok':True,'launched':True,'child_exit_code':0}),
 (1200,False,0,{'child_exit_code':0},{'ok':True,'launched':True,'child_exit_code':0}),
 (1200,True,1,{'child_exit_code':0},{'ok':True,'launched':True,'child_exit_code':0}),
 (1200,True,0,{'child_exit_code':0,'timed_out':True},{'ok':True,'launched':True,'child_exit_code':0}),
 (1200,True,0,{'child_exit_code':0},{'ok':False,'launched':False,'child_exit_code':0}),
])
def test_missing_capture_timeout_and_launcher_contracts(frames,image,transport,private,public):
    assert not module.accepted(private,public,BASE+NATIVE,frames,image,transport)

@pytest.mark.parametrize('configured,draw,metrics,refusals,expected',[
 (True,3,12,0,True),(False,3,12,0,False),(True,0,12,0,False),
 (True,3,0,0,False),(True,3,12,1,False)])
def test_ru_public_entrypoint_requires_observed_translated_ui(configured,draw,metrics,refusals,expected):
    text=BASE+NATIVE
    if configured:text+='[at1-text] configured source-bound mode=present\n'
    text+=f'[at1-ui] targets=263 unique_seen=2 draw={draw} metrics={metrics} refusals={refusals}\n'
    assert module.accepted({'child_exit_code':0,'timed_out':False},
        {'ok':True,'launched':True,'child_exit_code':0},text,1200,True,0,'ru-opening') is expected


def test_present_capture_requires_matching_source_token_and_drawable(tmp_path):
    target = tmp_path/'present_00120.ppm'
    rgb = bytes(range(18))
    data = b'P6\n# native-wgpu-drawable source_frame=120 source=640x448 viewport=1,0,2,2 blit_flags=0xC0000004\n3 2\n255\n'+rgb
    target.write_bytes(data)
    assert module.present_capture_info(target, 120) == {
        'source_frame':120, 'source_size':[640,448], 'viewport':[1,0,2,2], 'size':[3,2], 'blit_flags':'0xc0000004'}
    with pytest.raises(ValueError):
        module.present_capture_info(target, 121)
    target.write_bytes(target.read_bytes().replace(b'viewport=1,0,2,2', b'viewport=2,0,2,2'))
    with pytest.raises(ValueError):
        module.present_capture_info(target, 120)
    target.write_bytes(data.replace(b'0xC0000004', b'0x1C0000004'))
    with pytest.raises(ValueError, match='invalid native drawable header'):
        module.present_capture_info(target, 120)
    target.write_bytes(data.replace(b'source=640x448', b'gs=640x448'))
    with pytest.raises(ValueError, match='invalid native drawable header'):
        module.present_capture_info(target, 120)


def test_owned_log_remains_available_after_fatal_exit_before_public_json(tmp_path):
    data = tmp_path/'user-data'
    logs = data/'logs'
    logs.mkdir(parents=True)
    (logs/'launcher-410-1.log').write_text('unrelated')
    assert module.read_native_log(data, {'pid':41}, {}) == ''
    crash = logs/'launcher-41-2.log'
    crash.write_text('[crash] fatal')
    assert module.read_native_log(data, {'pid':41}, {}) == '[crash] fatal'
    other = logs/'launcher-41-3.log'
    other.write_text('second file, ambiguous')
    assert module.read_native_log(data, {'pid':41}, {}) == ''
    other.unlink()
    crash.unlink()
    crash.symlink_to(tmp_path/'outside.log')
    with pytest.raises(RuntimeError, match='escaped isolated user data'):
        module.read_native_log(data, {'pid':41}, {})


@pytest.fixture
def public_probe(tmp_path, monkeypatch):
    """Run the real probe against an owned launcher/log boundary, without a game."""
    root = tmp_path/'player'
    source = root/'game-data'
    source.mkdir(parents=True)
    for name in ('boot.elf', 'disc.at1layout', 'manifest.json'):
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
                'boot_elf':str(source/'boot.elf'), 'disc_layout':str(source/'disc.at1layout'),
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
                    f'[disc] {source}/disc.at1layout: 118 installed files, 1847248 compatibility sectors\n')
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


@pytest.mark.parametrize('bound,ok', [('7980:8020', True), ('7980:8100', False), ('8000:9999', False), (None, True)])
def test_encounter_diagnostic_in_owned_windows_environment(public_probe, monkeypatch, bound, ok):
    name = 'AT1_QA_ENCOUNTER_SOURCE'
    if bound is None:
        monkeypatch.delenv(name, raising=False)
    else:
        monkeypatch.setenv(name, bound)
    monkeypatch.delenv('WSLENV', raising=False)
    cfg = Path(module.os.environ['AGENT_OUT_DIR'])/'private-launch.json'
    if not ok:
        with pytest.raises(SystemExit):
            public_probe('--frames', '8120')
        assert not cfg.exists()
    else:
        code, _ = public_probe('--frames', '8120')
        assert code == 0
        assert json.loads(cfg.read_text())['environment'].get(name) == bound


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


@pytest.mark.parametrize('args', [('--frames', '40100'), ('--route', '--frames', '60001')])
def test_campaign_limits_do_not_extend_ordinary_or_unbounded_probes(public_probe, args):
    with pytest.raises(SystemExit) as error:
        public_probe(*args)
    assert error.value.code == 2


@pytest.mark.parametrize('args', [('--non-interactive',), ('--qa-gpu-backend', 'vulkan'),
                                  ('--qa-fmv-whole',), ('--qa-fmv-original',), ('--qa-native-encounter-only',)])
def test_probe_rejects_removed_flags_before_preparing_launch(public_probe, capsys, args):
    with pytest.raises(SystemExit) as error:
        public_probe(*args)
    assert error.value.code == 2
    assert f'unrecognized arguments: {args[0]}' in capsys.readouterr().err
    assert not (Path(module.os.environ['AGENT_RUN_DIR'])/'isolated-user-data').exists()


@pytest.mark.parametrize('requested,log_backend,actual,frames,expected_code', [
    ('vulkan', 'Vulkan', 'vulkan', 60000, 0),
    ('dx12', 'Direct3D 12', 'dx12', 36000, 0),
    ('dx12', 'Vulkan', 'vulkan', 600, 2),
])
def test_probe_forwards_canonical_flags_and_checks_backend(
        public_probe, requested, log_backend, actual, frames, expected_code):
    dry_run = []
    args = ('--route', '--frames', str(frames), '--gpu-backend', requested)
    code, report = public_probe(*args, extra_log=f'[gpu] graphics API: {log_backend}\n', dry_run_args=dry_run)
    assert code == expected_code
    assert report['gpu_backend'] == {'requested':requested, 'actual':actual}
    assert report['observed_frames'] == frames
    ix = dry_run.index('--gpu-backend')
    assert dry_run[ix+1] == requested
    ix = dry_run.index('--frames')
    assert dry_run[ix+1] == str(frames)
    assert not {'--non-interactive', '--qa-gpu-backend', '--qa-fmv-whole'} & set(dry_run)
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


def test_presentation_settings_keep_request_grid_and_desktop_separate():
    settings = '[present-settings] requested_cap=360 requested_motion_hz=360 motion_grid_hz=360 desktop_mode_hz=240'
    assert module.presentation_settings('other log lines\r\n' + settings + '\r\n') == {
        'requested_cap': 360, 'requested_motion_hz': 360, 'motion_grid_hz': 360, 'desktop_mode_hz': 240}
    assert module.presentation_settings(settings.replace('motion_grid_hz=360', 'motion_grid_hz=60'))['motion_grid_hz'] == 60
    assert module.presentation_settings(settings.replace('desktop_mode_hz=240', '')) == {}


def test_held_world_witness_accepts_distinct_slot_eleven(tmp_path):
    data = tmp_path / 'data'
    data.mkdir()
    for index, case in enumerate(('left', 'middle', 'right')):
        (data / f'motion-{case}.ppm').write_bytes(
            b'P6\n# native-wgpu-scene-before-window-hud\n1 1\n255\n' + bytes((index, 0, 0)))
    path = data / 'motion-witness.json'
    payload = {'format': 'at1-motion-witness-v1', 'presented': True, 'stage': 'native-scene-before-window-hud',
               'window_hud': 'frozen-held', 'left': 60, 'right': 62, 'slot': 11,
               'numerator': 30_555_556, 'denominator': 33_333_334, 'width': 1, 'height': 1}
    path.write_text(json.dumps(payload), encoding='utf-8')
    out = tmp_path / 'out'
    out.mkdir()
    result = module.retain_motion_witness(data, out, (60, 62))
    assert (result['window_hud'], result['left'], result['right'], result['slot']) == ('frozen-held', 60, 62, 11)
    for changes in ({'slot': 12}, {'right': 63}, {'right': 61, 'slot': 5}, {'right': 61, 'slot': 6, 'window_hud': 'absent'}):
        path.write_text(json.dumps(payload | changes), encoding='utf-8')
        with pytest.raises(ValueError, match='witness tokens'):
            module.retain_motion_witness(data, out, (60, 63))
