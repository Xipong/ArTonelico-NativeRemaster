"""Pinned Reyvateil root availability, portrait and child routing."""
import unittest

from menu_source_runner import run_menu_source


class ReyvateilSource(unittest.TestCase):
    def test_actual_root_initializer_and_routing(self):
        run_menu_source('reyvateil_source', [
            ('reyv_initialize', 0x2d4c8c, 0x2d4dec),
            ('reyv_update', 0x2d4dec, 0x2d4f18),
        ], 'Reyvateil source PASS', table=(0x6f2028, 32))


if __name__ == '__main__':
    unittest.main()
