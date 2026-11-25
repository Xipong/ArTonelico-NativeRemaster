"""Exercise private PLAYER launch admission using an inert Win32 child."""
import json
import os
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = Path('/mnt/c/Windows/System32')


@pytest.mark.skipif(os.name != 'nt' and not (WINDOWS / 'cmd.exe').exists(),
                    reason='requires native Windows or WSL interop')
def test_private_launch_requires_explicit_unpaced_opt_in(tmp_path):
    def winpath(path):
        if os.name == 'nt':
            return str(path)
        return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()

    system = Path(os.environ['SystemRoot']) / 'System32' if os.name == 'nt' else WINDOWS
    exe = winpath(system / 'cmd.exe')
    launcher = [str(system / 'WindowsPowerShell/v1.0/powershell.exe'), '-NoProfile',
                '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                winpath(ROOT / 'tools/windows_private_launch.ps1')]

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
