"""Exercise the production Items desktop coordinator with retail EE source."""
import os
from pathlib import Path
import sys
import unittest

import pytest

TESTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTS))
from items_kernel_sources import desktop_items_source, desktop_list_bodies, run_items_kernel


@pytest.mark.usefixtures('raw_aot')
class ItemsDesktop(unittest.TestCase):
    def test_native_kernel_and_coordinator(self):
        elf, raw = (Path(os.environ[key]) for key in ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED'))
        bodies = desktop_list_bodies(elf, raw)
        head, tail = (TESTS / 'items_desktop_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
        run_items_kernel(desktop_items_source(head, tail, bodies), elf, optimization='-O1',
                         sanitize=os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1')


if __name__ == '__main__':
    unittest.main()
