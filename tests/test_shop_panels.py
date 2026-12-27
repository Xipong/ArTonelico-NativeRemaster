"""Exercise the shop packet producers and the preview camera together."""
import os
from pathlib import Path

from shop_packet_sources import compile_and_run, run_numbers, run_panels, section
from ui_source_oracle import wide_features


def test_shop_numbers(wide_stage):
    run_numbers('shop_numbers.cpp', extra_runs=(('preview',), ('footer',)))


def test_shop_panels(wide_stage):
    run_panels('shop_panels.cpp', extra_runs=(('preview',), ('footer',), ('highlight',)))


def test_shop_preview_projection(raw_aot):
    elf = Path(os.environ['AT1_ELF'])
    raw, wide = wide_features(raw=raw_aot, elf=elf)
    transforms = wide['unit_0090.cpp'].decode()
    parts = (
        ('identity', transforms, 0x341f68, 0x341f90),
        ('multiply', transforms, 0x341c70, 0x341cb8),
        ('projection', transforms, 0x342450, 0x342788),
        ('camera', raw['unit_000B.cpp'].decode(), 0x12c8b8, 0x12c970),
    )
    bodies = ''.join(f'void {name}(Cpu&c,unsigned depth){{\n{section(unit, lo, hi)}}}\n'
                     for name, unit, lo, hi in parts)
    source = Path(__file__).with_name('shop_preview_projection.cpp').read_text()
    compile_and_run(source.replace('// PRODUCERS', bodies), elf)
