"""Exercise the Items desktop coordinator with widescreen render packets."""
import os
from pathlib import Path
import sys
import unittest

import pytest

TESTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTS))
from items_kernel_sources import (
    WIDE_LIST_KERNEL_SOURCES, desktop_items_source, desktop_list_bodies,
    run_items_kernel, wide_list_producers,
)


@pytest.mark.usefixtures('raw_aot', 'wide_stage')
class WideItemsDesktop(unittest.TestCase):
    def test_native_kernel_and_coordinator(self):
        elf, raw, stage = (Path(os.environ[key]) for key in
                           ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED', 'AT1_WIDE_GENERATED'))
        bodies = desktop_list_bodies(elf, raw, cancel=True)
        sys.path.insert(0, str(TESTS.parent / 'tools'))
        bodies += wide_list_producers(stage, elf)
        endpoints = (TESTS / 'items_source_endpoints.hpp').read_text()
        endpoints=endpoints.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
        endpoints=endpoints.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
        head, tail = (TESTS / 'items_desktop_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
        source = desktop_items_source(head, tail, bodies, endpoints=endpoints, wide=True)
        run_items_kernel(source, elf, optimization='-O1', owners=WIDE_LIST_KERNEL_SOURCES,
                         sanitize=os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1',
                         flags=('-DAT1_TEST_WIDE_PACKETS',))


if __name__ == '__main__':
    unittest.main()
