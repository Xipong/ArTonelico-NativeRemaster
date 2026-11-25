"""Native wide scene places a complete Burst run, never the canonical draw."""
import struct

from test_pc_scene_portrait_atomic import run_scene_fixture


def test_battle_percent_scene_admission(tmp_path):
    run_scene_fixture(tmp_path, 'pc_scene_battle_percent_wgpu.cpp', tmp_path)
    images = [(tmp_path / f'{i}.rgba').read_bytes() for i in range(4)]
    assert images[0] == images[3], 'wrong-epoch ticket changed the scene'
    width, height = 1301, 733
    pitch = (width * 4 + 255) & ~255

    def pixel(image, scene_x, scene_y):
        x = int(scene_x * width / 640)
        y = int(scene_y * height / 448)
        return struct.unpack_from('<I', image, y * pitch + 4 * x)[0] & 0xffffff

    background = 0x334455
    ink = 0x1167d1
    old, new = 0.75 * 490 + 80, 0.75 * 624 + 80
    assert pixel(images[0], old, 165) == ink
    assert pixel(images[0], new, 165) == background
    assert pixel(images[1], old, 165) == background
    assert pixel(images[1], new, 165) == ink
    # Check the whole attachment, not just the existence of a second draw at
    # the new position: no copy of the old percentage may remain on it.
    def covered(image):
        result = set()
        for y in range(height):
            row = image[y * pitch:y * pitch + width * 4]
            for x, (rgb,) in enumerate(struct.iter_unpack('<I', row)):
                if rgb & 0xffffff == ink:
                    result.add((x, y))
                else:
                    assert rgb & 0xffffff == background
        return result

    for mode, (x0, y0, scale, inset) in enumerate(((485, 156, .75, 80), (531, 151, .75, 80),
                                                    (485, 156, 1, 0))):
        xs = [x for x in range(width) if inset + scale * x0 <= (x + .5) * 640 / width
              < inset + scale * (x0 + 98)]
        ys = [y for y in range(height) if y0 <= (y + .5) * 448 / height < y0 + 22]
        assert covered(images[mode]) == {(x, y) for x in xs for y in ys}
    # The valid ticket is ignored in the classic presentation.
    assert pixel(images[2], 490, 165) == ink
    assert pixel(images[2], 624, 165) == background
