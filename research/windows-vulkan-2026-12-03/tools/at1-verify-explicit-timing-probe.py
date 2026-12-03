from pathlib import Path
import json
import os
from runpy import run_path
import tempfile

import pytest


root = Path('/home/lab/agent-work-main/tmp/at1-dec03-remove-title-timing')
fixture = run_path(str(root / 'tests/test_probe_portable.py'))['public_probe'].__wrapped__
with tempfile.TemporaryDirectory(prefix='at1-probe-timing-') as name, pytest.MonkeyPatch.context() as monkeypatch:
    probe = fixture(Path(name), monkeypatch)
    write_bytes = Path.write_bytes

    def write_fixture(file, data):
        if file.name == 'closing.ppm':
            file.with_name('frame-timing.txt').write_text(
                'frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes audio_ms\n'
                '2 16.67 1.00 0.00 14.00 0 80\n'
                '3 16.67 1.00 0.00 14.00 0 80\n',
            )
        return write_bytes(file, data)

    monkeypatch.setattr(Path, 'write_bytes', write_fixture)
    code, report = probe(
        '--frames', '3', '--frame-timing', '--real-audio', '--gpu-backend', 'vulkan',
        '--present-mode', 'fifo', '--pipeline-timing', 'gpu',
        extra_log='[gpu] AMD test adapter on Vulkan\n[gpu] graphics API: Vulkan\n'
                  '[audio] default output fixture speakers (wasapi): callback PCM16 stereo 48000 Hz\n',
    )
    env = json.loads((Path(os.environ['AGENT_OUT_DIR']) / 'private-launch.json').read_text())['environment']
    assert code == 0 and report['pipeline_timing']['mode'] == 'gpu'
    assert env['AT1_HAL_QUEUE_TIMING'] == '1' and env['AT1_SOURCE_ACK_ROUTE'] == '1'
    print('CLI --pipeline-timing gpu passed exact HAL and source-ACK environment to owned launch')
