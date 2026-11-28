"""Exercise the real point sampler and BC3 atlas used by the Burst frame."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os

import pytest
from test_pc_scene_portrait_atomic import ROOT, run_scene_fixture


def test_localized_battle_point_footprint(tmp_path):
    dds = Path(os.getenv('AT1_BATTLE_ATLAS_DDS', ROOT / 'localization/ru-opening/textures' /
                         'e5ed0e7dc6babf77-ca017aa60ebcf47d-00001e13.dds'))
    if not dds.is_file():
        pytest.skip('supply the private AT_BATTLE localization atlas via AT1_BATTLE_ATLAS_DDS')
    assert hashlib.sha256(dds.read_bytes()).hexdigest() == 'c69bdf6798dbf11148bb13d9c11d1be275b30bb6285fce773f75c46db4389160'
    np = pytest.importorskip('numpy')
    Image = pytest.importorskip('PIL.Image')
    run_scene_fixture(tmp_path, 'pc_scene_battle_atlas_wgpu.cpp', dds, tmp_path)
    atlas = np.asarray(Image.open(dds).convert('RGBA'), dtype=np.float64)
    bg = np.array([105, 38, 163])
    for w, h in ((3200, 1800), (1301, 733)):
        pitch = (w+63)//64*64
        read = np.fromfile(tmp_path / f'{w}.rgba', np.uint8).reshape(h, pitch, 4)[:, :w, :3]
        x = ((np.arange(w)+.5)*640/w - 80)/.75
        y = (np.arange(h)+.5)*448/h
        clipped = intentional = 0
        for x0, y0, sy, u, v, repeats in ((380,205,106,0,22,False), (380,311,35,26,22,False), (450,300,14,0,120,True)):
            # Avoid exact hardware interpolation ties; endpoint clamping and wrap
            # are tested on both odd and QHD extents, with all interior samples.
            sx, sv = (x-x0+u+.5)*4, (y-y0+v+.5)*4
            ix = np.flatnonzero((x >= x0) & (x < x0+26) & (abs(sx-np.rint(sx)) > .0005))
            iy = np.flatnonzero((y >= y0) & (y < y0+sy) & (abs(sv-np.rint(sv)) > .0005))
            a, b = np.floor(sx[ix]).astype(int), np.floor(sv[iy]).astype(int)
            clip_a, clip_b = np.clip(a,4*u,4*(u+26)-1), np.clip(b,4*v,4*(v+sy)-1)
            tex = atlas[(clip_b % 512)[:,None], (clip_a % 1024)[None,:]]
            t = tex[...,3:]/128
            expected = np.clip(np.rint(tex[...,:3]*t + bg*(1-t)),0,255)
            error = abs(read[iy[:,None],ix[None,:]]-expected)
            bad = np.any(error > 4, axis=2)
            assert not np.any(bad), (w,h,y0,np.count_nonzero(bad),int(error.max()),
                                    int(iy[np.argwhere(bad)[0][0]]) if np.any(bad) else 0)
            clipped += np.count_nonzero(b != clip_b) if not repeats else 0
            intentional += np.count_nonzero((b >= 512) & (b == clip_b)) if repeats else 0
        assert clipped and intentional
