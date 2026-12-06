"""A dialogue advanced on the retail PLAYER must replay with the same visible frames."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys

import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from native_state_layout import prepare_qa_resume

FRAMES = (15012, 15100, 15160, 15220)


def test_dialogue_advances_and_replays(tmp_path):
    if not os.getenv('AT1_DIALOGUE_STATE'):
        pytest.skip('set AT1_DIALOGUE_STATE for the EE 15000 dialogue route')
    player, install, state, card = (
        Path(os.environ[key]).resolve(strict=True) for key in
        ('AT1_RETAIL_PLAYER', 'AT1_INSTALLED_GAME_DATA', 'AT1_DIALOGUE_STATE', 'AT1_QA_CARD')
    )
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_PRESENT_FPS='60', PS2_NO_LIMIT='0', PS2_RENDER_PERCENT='100',
               PS2_FULLSCREEN='0', PS2_WINDOW_WIDTH='640', PS2_WINDOW_HEIGHT='480')
    if os.getenv('AT1_TEST_SOFTWARE_ADAPTER') == '1':
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'

    def run(name, controls, pad_script=None):
        user = tmp_path / name
        user.mkdir()
        captures = user / 'frames'
        captures.mkdir()
        resume = prepare_qa_resume(state, card, user, 15230)
        assert resume['loaded_frame'] == 15000
        args = [player, install, '--window', '--rtc', '1660000000', '--frames', '15230',
                '--load-state', user / 'resume.state', '--memcard', user / 'card.ps2',
                '--user-data', user, '--frames-dir', captures, *controls]
        for frame in FRAMES:
            args.extend(['--frame-at', str(frame)])
        launch_env = dict(env)
        if pad_script is not None:
            script = user / 'controller.txt'
            script.write_text(pad_script, encoding='ascii')
            launch_env['PS2_PAD_SCRIPT'] = str(script)
        result = subprocess.run(args, cwd=user, env=launch_env, capture_output=True, text=True, timeout=180)
        assert result.returncode == 0, result.stdout + result.stderr
        visible = []
        for frame in FRAMES:
            with Image.open(captures / f'frame_{frame:05d}.ppm') as shot:
                visible.append(hashlib.sha256(shot.convert('RGB').tobytes()).digest())
        return visible

    connected = '15001 plug 0\n'
    idle = run('idle', ['--no-record'], connected)
    recording = tmp_path / 'dialogue.replay'
    buttons = ''.join(f'{frame} button 0 b 5\n' for frame in (15048, 15102, 15156))
    active = run('advance', ['--record', recording], connected + buttons)
    assert recording.stat().st_size > 0
    assert active[0] == idle[0]
    assert active[1:] != idle[1:]
    assert run('replay', ['--replay', recording]) == active
