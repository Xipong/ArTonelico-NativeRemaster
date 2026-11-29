"""Exercise private PLAYER launch admission using an inert Win32 child."""
from datetime import datetime
import json
import os
from pathlib import Path
import subprocess
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = Path('/mnt/c/Windows/System32')


pytestmark = pytest.mark.skipif(os.name != 'nt' and not (WINDOWS / 'cmd.exe').exists(),
                                reason='requires native Windows or WSL interop')


def winpath(path):
    if os.name == 'nt':
        return str(path)
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


def system_dir():
    return Path(os.environ['SystemRoot']) / 'System32' if os.name == 'nt' else WINDOWS


def private_launcher():
    return [str(system_dir() / 'WindowsPowerShell/v1.0/powershell.exe'), '-NoProfile',
            '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
            winpath(ROOT / 'tools/windows_private_launch.ps1')]


def test_private_launch_requires_explicit_unpaced_opt_in(tmp_path):
    exe = winpath(system_dir() / 'cmd.exe')
    launcher = private_launcher()

    def run(case, tail, **extra):
        cfg = tmp_path / (case + '.json')
        log = tmp_path / (case + '.log')
        cfg.write_text(json.dumps({'executable': exe, 'command_line': f'"{exe}" /d /c rem {tail}',
                                   'cwd': winpath(tmp_path), 'log': winpath(log),
                                   'timeout_seconds': 6, **extra}), encoding='utf-8')
        result = subprocess.run([*launcher, '-Config', winpath(cfg)], capture_output=True, timeout=20)
        return result, log.exists()

    for case, opt in [('missing', {}), ('string', {'allow_unpaced': 'true'})]:
        result, started = run(case, '"--no-limit"', **opt)
        assert result.returncode != 0 and not started
        assert b'allow_unpaced' in result.stderr

    for case, tail, opt in [('paced', '"a path with --no-limit in it"', {}),
                            ('authorized', '--no-limit', {'allow_unpaced': True})]:
        result, started = run(case, tail, **opt)
        assert result.returncode == 0 and started, result.stderr
        receipt = json.loads(result.stdout)
        assert receipt['child_exit_code'] == 0 and not receipt['timed_out']

def test_private_launch_serializes_children_and_cancels_before_creating_a_desktop(tmp_path):
    launcher = private_launcher()
    shell = winpath(system_dir() / 'WindowsPowerShell/v1.0/powershell.exe')
    cmd = winpath(system_dir() / 'cmd.exe')
    release = tmp_path / 'release-holder'
    release_arg = winpath(release).replace("'", "''")
    hold = f"while (!(Test-Path -LiteralPath '{release_arg}')) {{ Start-Sleep -Milliseconds 100 }}"

    def start(case, child, arguments, seconds):
        cfg = tmp_path / f'{case}.json'
        log = tmp_path / f'{case}.log'
        live = tmp_path / f'{case}.live'
        cfg.write_text(json.dumps({
            'executable': child, 'command_line': subprocess.list2cmdline([child, *arguments]),
            'cwd': winpath(tmp_path), 'log': winpath(log), 'timeout_seconds': seconds,
            'live_status': winpath(live),
            'environment': {'AT1_SOURCE_ACK_ROUTE': '1', 'AT1_PRIVATE_TEST_SECRET': 'test-value'},
        }), encoding='utf-8')
        process = subprocess.Popen([*launcher, '-Config', winpath(cfg)], stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE)
        return process, log, live

    def receipt(process, code):
        result, error = process.communicate(timeout=20)
        assert process.returncode == code, (result, error)
        return json.loads(result)

    def check_clock(result):
        assert result['render_gate_acquired'] and result['cpu_times_valid']
        assert result['qpc_frequency_hz'] > 0
        assert 0 < result['qpc_create_begin'] <= result['qpc_create_end'] <= result['qpc_exit_observed']
        assert datetime.fromisoformat(result['child_start_utc']) <= datetime.fromisoformat(result['child_end_utc'])
        assert result['inherited_diagnostics']['AT1_SOURCE_ACK_ROUTE'] == '1'
        assert 'AT1_PRIVATE_TEST_SECRET' not in result['inherited_diagnostics']

    holder, _, live = start('holder', shell, ['-NoProfile', '-NonInteractive', '-Command', hold], 25)
    with holder:
        try:
            wait_until = time.monotonic() + 12
            while not live.is_file() and holder.poll() is None and time.monotonic() < wait_until:
                time.sleep(.05)
            assert live.is_file(), holder.communicate(timeout=2)
            identity = json.loads(live.read_text(encoding='utf-8'))

            blocked, blocked_log, blocked_live = start('blocked', cmd, ['/d', '/c', 'rem'], 1)
            with blocked:
                timeout = receipt(blocked, 1)
            assert timeout['timed_out'] and not timeout['cancelled']
            assert not timeout['render_gate_acquired'] and timeout['pid'] == 0
            assert timeout['render_gate_wait_seconds'] >= .9
            assert not blocked_log.exists() and not blocked_live.exists()

            cancelled, cancelled_log, cancelled_live = start('cancelled', cmd, ['/d', '/c', 'rem'], 10)
            cancelled_live.with_name(cancelled_live.name + '.cancel').touch()
            with cancelled:
                cancel = receipt(cancelled, 1)
            assert cancel['cancelled'] and not cancel['timed_out']
            assert not cancel['render_gate_acquired'] and cancel['pid'] == 0
            assert not cancelled_log.exists() and not cancelled_live.exists()

            follower, follower_log, follower_live = start('follower', cmd, ['/d', '/c', 'rem'], 10)
            with follower:
                assert not follower_log.exists() and not follower_live.exists()
                release.touch()
                second = receipt(follower, 0)
        finally:
            release.touch()
        first = receipt(holder, 0)
    assert first['pid'] == identity['pid'] and second['pid'] != first['pid']
    check_clock(first)
    check_clock(second)
    assert first['qpc_exit_observed'] <= second['qpc_create_begin']
    assert datetime.fromisoformat(first['child_end_utc']) <= datetime.fromisoformat(second['child_start_utc'])
