"""Compare decoded RGB from the reference EE 9600 opening-movie route."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys

import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from native_state_layout import prepare_qa_resume

EXPECTED_RGB = {
    9601: 'c6660ec8db4d72d0c34ca4619640338508c19f3c1097d81495992430f2ed5028',
    9607: 'f7f65100ecf1f2b1c136b56a57f4529480124742a48b12919b226d6da87ea438',
    9655: '911e544ee3609bb8669b5aa16876f1459a1910f03e820900336aa2238ff490bb',
    9660: '718764914319ae652a118c00238583f20f0dba3a0e53c9031f17383faf1dd096',
    9720: '6fdb80ec8f12b6c2129e8374598384ebe7661fdf12df8fd08bc869124a02d75c',
    9727: 'f6a15c01bd8567cb916fddaf2024d1c2fa1c24833a722515a5479c229459999a',
    9780: 'c6cca839f89bdc2eb5d17203e7845457d5c7b79fbb3fda30fdd994bf47035d9b',
    9800: 'a6e22d542bf347ad3ad8e93e36e8ebdeb0837513225c0e674dccf8bd8a7459fc',
    9801: 'a6e22d542bf347ad3ad8e93e36e8ebdeb0837513225c0e674dccf8bd8a7459fc',
    9831: 'ab4c3299ee07872d308a39a0f4bf78490d6685f935278a03a951cb2104b39b8e',
    9840: '1de6a01bf8f64952169275b2befb896ed1e226270948a7dc796993d06aa731d9',
}


def test_retail_movie_playback(tmp_path):
    names = ('AT1_RETAIL_PLAYER', 'AT1_INSTALLED_GAME_DATA',
             'AT1_RETAIL_MOVIE_STATE', 'AT1_RETAIL_MOVIE_CARD')
    if not any(os.getenv(name) for name in names[2:]):
        pytest.skip('set AT1_RETAIL_MOVIE_STATE and AT1_RETAIL_MOVIE_CARD for the EE 9600 route')
    assert all(os.getenv(name) for name in names), f'incomplete retail environment: {names}'
    player, install, state, card = [Path(os.environ[name]).resolve(strict=True) for name in names]
    user = tmp_path / 'user'
    images = tmp_path / 'images'
    user.mkdir()
    images.mkdir()
    resume = prepare_qa_resume(state, card, user, 9840)
    assert resume['loaded_frame'] == 9600
    env = {k: v for k, v in os.environ.items() if not k.startswith(('AT1_', 'PS2_'))}
    env.update(PS2_NO_LIMIT='0', PS2_PRESENT_FPS='60', PS2_RENDER_PERCENT='100',
               PS2_WINDOW_WIDTH='640', PS2_WINDOW_HEIGHT='480', PS2_FULLSCREEN='0',
               PS2_PC_DEFAULT_CARD='1', PS2_AUDIO_BUFFER='1024', XDG_CACHE_HOME=str(tmp_path / 'cache'))
    if os.getenv('AT1_TEST_SOFTWARE_ADAPTER') == '1':
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    command = [player, install, '--window', '--rtc', '1660000000', '--frames', '9840',
               '--load-state', user / 'resume.state', '--memcard', user / 'card.ps2',
               '--user-data', user, '--no-record', '--frames-dir', images]
    for frame in (9648, 9702, 9756, 9810):
        command.extend(['--press', f'{frame}:circle:5'])
    for frame in EXPECTED_RGB:
        command.extend(['--frame-at', str(frame)])
    with (tmp_path / 'player.log').open('w') as log:
        subprocess.run(command, cwd=tmp_path, env=env, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=240)
    for frame, expected in EXPECTED_RGB.items():
        with Image.open(images / f'frame_{frame:05}.ppm') as image:
            assert image.size == (640, 480), frame
            assert hashlib.sha256(image.convert('RGB').tobytes()).hexdigest() == expected, frame
