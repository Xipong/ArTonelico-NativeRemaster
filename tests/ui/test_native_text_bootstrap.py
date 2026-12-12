"""Start the shipped PLAYER against installed data and the bundled Russian packages."""
import os
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_player_starts_with_stock_and_observed_russian_text(tmp_path):
    if not os.getenv('AT1_RETAIL_PLAYER'):
        pytest.skip('set AT1_RETAIL_PLAYER and AT1_INSTALLED_GAME_DATA for a retail cold boot')
    from PIL import Image
    player = Path(os.environ['AT1_RETAIL_PLAYER']).resolve(strict=True)
    install = Path(os.environ['AT1_INSTALLED_GAME_DATA']).resolve(strict=True)
    stage = tmp_path / 'bundle'
    stage.mkdir()
    executable = stage / player.name
    shutil.copy2(player, executable)
    shutil.copytree(ROOT / 'assets/fonts', stage / 'assets/fonts')
    packages = ROOT / 'localization/ru-opening'
    localization = dict(PS2_AT1_TEXT_PACKAGE=str(packages / 'opening.at1ru'),
                        PS2_AT1_UI_PACKAGE=str(packages / 'basic-ui.at1ui'),
                        PS2_AT1_TEXT_MODE='observe', PS2_AT1_TEXT_PROPORTIONAL='1')
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}

    def boot(name, settings, expect_success=True):
        user = tmp_path / name
        user.mkdir()
        images = user / 'frames'
        images.mkdir()
        save = user / 'cold.state'
        result = subprocess.run(
            [executable, install, '--frames', '18', '--rtc', '1660000000', '--no-record',
             '--user-data', user, '--memcard', user / 'card.ps2', '--save-state', f'4:{save}',
             '--frames-dir', images, '--frame-at', '16'],
            env={**env, **settings}, cwd=user, text=True, capture_output=True, timeout=180)
        if not expect_success:
            assert result.returncode != 0, result.stdout + result.stderr
            assert not save.exists()
            return
        assert result.returncode == 0, result.stdout + result.stderr
        assert save.is_file() == (name == 'stock')
        with Image.open(images / 'frame_00016.ppm') as frame:
            return frame.convert('RGB').tobytes()

    stock = boot('stock', {})
    assert boot('observe', localization) == stock
    corrupt = stage / 'invalid.at1ru'
    corrupt.write_bytes(b'unsupported text package')
    boot('broken-package', {**localization, 'PS2_AT1_TEXT_PACKAGE': str(corrupt)}, False)
