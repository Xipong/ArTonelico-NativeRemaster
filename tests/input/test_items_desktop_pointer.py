"""Exercise the production Items desktop coordinator with retail EE source."""
import os
from pathlib import Path

from items_kernel_sources import desktop_items_source, desktop_list_bodies


def test_native_kernel_and_coordinator(raw_aot, desktop_kernel):
    elf = Path(os.environ['AT1_ELF'])
    bodies = desktop_list_bodies(elf, raw_aot)
    tail = (Path(__file__).resolve().parents[1] / 'items_desktop_fixture.cpp').read_text()
    desktop_kernel(desktop_items_source(tail, bodies), elf, optimized=True)
