"""Replay the same inn exit and compare the localized retail PLAYER frames."""
import os
from pathlib import Path
import shutil
import subprocess

import pytest
from PIL import Image, ImageChops


ROOT = Path(__file__).resolve().parents[3]
INN = (990, 1050, 1080, 1130)
TOWN = (1220, 1280, 1370, 1440, 1520)
PRESSES = (
    '375:start:8', '470:circle:8', '550:circle:8', '620:down:4',
    '700:circle:8', '800:circle:8', '1050:down:180', '1130:right:380', '1370:down:160',
)


def play(folder, player, install, card, ru, wide):
    folder.mkdir()
    shutil.copyfile(card, folder / 'card.ps2')
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    if os.getenv('AT1_TEST_SOFTWARE_ADAPTER') == '1':
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    env.update(PS2_RENDER_PERCENT='100', PS2_NO_WATCHDOG='1', PS2_PLAYER_LANGUAGE='japanese')
    if ru:
        env.update(PS2_PLAYER_LANGUAGE='ru-opening', PS2_PLAYER_RU_AVAILABLE='1',
                   PS2_AT1_TEXT_PACKAGE=str(ru / 'story.at1ru'),
                   PS2_AT1_UI_PACKAGE=str(ru / 'ui.at1ui'),
                   PS2_AT1_NATIVE_LABELS=str(ru / 'menu.at1labels'),
                   PS2_AT1_BATTLE_TEXT=str(ROOT / 'localization/ru-opening/battle.at1text'),
                   PS2_AT1_NATIVE_BATTLE_NAMES='1', PS2_AT1_NATIVE_BATTLE_HEADINGS='1',
                   PS2_AT1_NATIVE_BATTLE_COMMANDS='1', PS2_AT1_NATIVE_BATTLE_STATS='1',
                   PS2_AT1_TEXT_MODE='present', PS2_AT1_TEXT_PROPORTIONAL='1',
                   PS2_AT1_TEXT_FONT_PROFILE='mplus-rounded-medium',
                   PS2_AT1_TEXT_FONT=str(ROOT / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'))
    args = [player, install, '--memcard', folder / 'card.ps2', '--user-data', folder,
            '--rtc', '1660000000', '--skip-title-opening', '--frames', '1560', '--no-record',
            '--frames-dir', folder, '--frame-every', '0']
    if wide:
        args.append('--widescreen')
    for frame in INN + TOWN:
        args.extend(('--frame-at', str(frame)))
    for press in PRESSES:
        args.extend(('--press', press))
    with (folder / 'player.log').open('wb') as log:
        subprocess.run(args, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=1200)


def compare(jp, ru, wide):
    # Fixed reference regions from the JP draw positions at 100% render
    # scale. Exclude the button bevels and the gaps between text rows.
    size = (640, 360) if wide else (597, 448)
    title = (126, 308, 213, 339) if wide else (58, 384, 165, 422)
    left, right = (392, 532) if wide else (389, 562)
    scale = size[1] / 448
    labels = [(left, round((22 + 30*i)*scale), right, round((47 + 30*i)*scale)) for i in range(5)]
    previous = None
    for frame in INN + TOWN:
        name = f'frame_{frame:05d}.ppm'
        with Image.open(jp / name) as a, Image.open(ru / name) as b:
            assert a.size == b.size == size and a.mode == b.mode == 'RGB', frame
            diff = ImageChops.difference(a, b)
            if frame in INN:
                # Identical empty / frozen captures are not a successful walk.
                if previous is not None and frame > 1050:
                    assert ImageChops.difference(previous, a).getbbox(), ('frozen inn', frame)
                previous = a.copy()
            else:
                for box in [title, *labels]:
                    assert diff.crop(box).getbbox(), ('missing translation difference', frame, box)
                    diff.paste((0, 0, 0), box)
            assert diff.getbbox() is None, ('unexpected pixel changes', frame, diff.getbbox())


@pytest.mark.parametrize('wide', (False, True), ids=('4x3', '16x9'))
def test_karulu_player(tmp_path, wide):
    if not os.getenv('AT1_KARULU_CARD'):
        pytest.skip('requires the inn route card and built RU packages')
    player, install, card, ru = (Path(os.environ[key]).resolve(strict=True) for key in
                                 ('AT1_RETAIL_PLAYER', 'AT1_INSTALLED_GAME_DATA',
                                  'AT1_KARULU_CARD', 'AT1_KARULU_RU'))
    for name in ('story.at1ru', 'ui.at1ui', 'menu.at1labels'):
        assert (ru / name).is_file(), name
    jp_dir, ru_dir = tmp_path / 'jp', tmp_path / 'ru'
    play(jp_dir, player, install, card, None, wide)
    play(ru_dir, player, install, card, ru, wide)
    compare(jp_dir, ru_dir, wide)
