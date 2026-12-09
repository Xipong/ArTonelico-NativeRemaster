"""Pinned Reyvateil deeper update/cancel predicates and cache mapping."""
import unittest

from menu_source_runner import run_menu_source


class ReyvateilDeeperSource(unittest.TestCase):
    def test_actual_deeper_handlers(self):
        run_menu_source('reyvateil_deeper_source', [
            ('stage2_update', 0x2d51dc, 0x2d5280),
            ('stage4_initialize', 0x2d55bc, 0x2d5668),
            ('stage4_update', 0x2d5668, 0x2d56bc),
            ('stage5_update', 0x2d58a8, 0x2d5984),
        ], 'Reyvateil deeper source PASS', require_elf=True)


if __name__ == '__main__':
    unittest.main()
