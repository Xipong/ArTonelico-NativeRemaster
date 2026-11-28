"""Exact retail producer cutover against unchanged legacy execution."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import subprocess

import pytest
import test_hse_pose_ingress as common
from test_native_animation_timing import source_unit
from instrument_hse_pose_cut_units import transform, transform_flush


def sha(data):
    return hashlib.sha256(data).hexdigest()


def test_hse_pose_cut_retail_transaction(tmp_path):
    data, units = (os.environ.get(k, '') for k in ('AT1_EFFECT_DATA', 'AT1_SYSTEM_MENU_GENERATED'))
    if not data or not units:
        pytest.skip('requires the pinned JP data and generated retail AOT')
    units = Path(units)
    # Run the unchanged reference ingress fixture and reuse its extracted assets,
    # loader and EE trig helpers. It authenticates the shared generated units.
    common.test_hse_pose_retail_producer(tmp_path)
    elf = Path(data)/'boot.elf'
    raw = (units/'unit_0009.cpp').read_bytes()
    original = elf.read_bytes()
    with pytest.raises(ValueError, match='unsupported'):
        transform(raw+b' ', original)
    with pytest.raises(ValueError, match='unsupported'):
        transform(raw, original+b' ')
    overlay = tmp_path/'cut-unit.cpp'
    tool = common.ROOT/'tools/instrument_hse_pose_cut_units.py'
    subprocess.run([sys.executable, tool, '--input', units/'unit_0009.cpp', '--elf', elf,
                    '--output', overlay],check=True,timeout=30)
    changed = overlay.read_bytes()
    assert changed == transform(raw,original)
    s = changed.decode('ascii')
    a,b = (s.index(f'L_{pc:08X}:\n') for pc in (0x126328,0x126f18))
    draw = source_unit(overlay,'0009',0x126328,0x126f18,sha(s[a:b].encode())).replace('void unit_0009(', 'void draw(', 1)
    for pc in (0x126790,0x126abc):
        label = f'L_{pc:08X}:\n'
        assert draw.count(label)==1
        draw=draw.replace(label,label+'    writer_offsets.push_back(c.r[13].w[0]);\n')
    label = 'L_00126EA0:\n'
    assert draw.count(label)==1
    draw=draw.replace(label,label+'    if (resumes_to_force) c.budget = -1;\n')
    flush_unit = units/'unit_0001.cpp'
    with pytest.raises(ValueError, match='unsupported'):
        transform_flush(flush_unit.read_bytes()+b' ',original)
    flush_overlay = tmp_path/'cut-flush-unit.cpp'
    subprocess.run([sys.executable,tool,'--flush','--input',flush_unit,'--elf',elf,
                    '--output',flush_overlay],check=True,timeout=30)
    flush_text=flush_overlay.read_text('ascii')
    a,b=(flush_text.index(f'L_{pc:08X}:\n') for pc in (0x10694c,0x106a0c))
    flush = source_unit(flush_overlay,'0001',0x10694c,0x106a0c,sha(flush_text[a:b].encode('ascii')))
    mark = source_unit(units/'unit_0003.cpp','0003',0x10d908,0x10d980,'58e2d605f08407940fd839b182f3bc7863dd4ffcc5e4dc47296976190d9a863d')
    (tmp_path/'hse_pose_cut_retail_units.hpp').write_text(draw+flush+mark.replace('void unit_0003(', 'void mark(', 1))
    exe=tmp_path/'hse-pose-cut'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-g','-ffp-contract=off','-Wno-return-type',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',tmp_path,
                    '-I',common.RUNTIME/'include','-I',common.ENGINE/'include',
                    common.ROOT/'tests/rendering/effects/hse_pose_cut_cpu.cpp',common.ENGINE/'hse_geometry.cpp',
                    common.RUNTIME/'src/at1_native_effect_assets.cpp','-o',exe],check=True,timeout=90)
    subprocess.run([exe,elf,tmp_path/'retail'],check=True,timeout=40)
    p = subprocess.run([exe,elf,tmp_path/'retail','--committed-writer-drift'],timeout=40)
    assert p.returncode==73, 'a committed cut must not fall back to a second raster writer'
