"""A Vulkan adapter + valid capture is not a native-surface profile.

Regression witness: the single V15 private profile rendered via SDL fallback,
while receipt.native_renderer.backend still said 'own WGPU'. Exercise the real
probe's existing refusal, not an invented performance threshold. No game runs.
"""
from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import sys
import types

import pytest
from PIL import Image

PROJECT = Path(__file__).resolve().parents[1]


@pytest.mark.parametrize('actual_route,expected', [('WebGPU', 0), ('SDL', 2)])
def test_native_profile_requires_actual_webgpu_surface(tmp_path, monkeypatch, actual_route, expected):
    spec = importlib.util.spec_from_file_location('v15_profile_probe', PROJECT / 'tools/probe_native.py')
    probe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(probe)
    out = tmp_path / 'out'
    out.mkdir()
    runner, elf, disc = (tmp_path / n for n in ('runner.exe', 'game.elf', 'game.iso'))
    for path in (runner, elf, disc):
        path.write_bytes(b'isolated route fixture; not a game')
    monkeypatch.setenv('AGENT_OUT_DIR', str(out))
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setattr(sys, 'argv', [
        'probe_native', '--runner', str(runner), '--elf', str(elf), '--disc', str(disc),
        '--frames', '600', '--native-window', '--resolution', '1920x1080', '--scale', '4',
        '--frame-timing',
    ])
    monkeypatch.setattr(probe.subprocess, 'check_output', lambda command, **kw: command[-1] + '\n')

    def owned_launcher(command, **kwargs):
        config = json.loads(Path(command[-1]).read_text())
        env = config['environment']
        assert env['PS2_GS'] == 'gpu' and env['PS2_SCALE'] == '4'
        Path(config['log']).write_text(
            '[gpu] AMD Radeon on Vulkan\n'
            f'[window] presenting through {actual_route}\n'
            '[ee] halted: frame limit reached\n[ee] stopped after 600 frames\n'
        )
        Image.new('RGB', (16, 12), 'green').save(env['PS2_NATIVE_SNAPSHOT'])
        Path(env['PS2_FRAME_LOG']).write_text(
            'frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n'
            '2 16.67 8.00 1.00 0.00 42 0 80\n'
        )
        kwargs['stdout'].write((json.dumps({
            'pid': 123, 'child_exit_code': 0, 'timed_out': False,
        }) + '\n').encode())
        return types.SimpleNamespace(returncode=0)

    monkeypatch.setattr(probe.subprocess, 'run', owned_launcher)
    assert probe.main() == expected
    receipt = json.loads((out / 'probe-receipt.json').read_text())
    assert receipt['exit_code'] == 0
    assert receipt['observed_frames'] == 600 and receipt['captures']
    # This descriptive field alone must never be used to bless a profile.
    assert receipt['native_renderer']['backend'] == 'own WGPU'
    assert receipt['probe_exit_code'] == expected
    assert receipt['execution_status'] == ('bounded-run-complete' if expected == 0 else 'blocked')
