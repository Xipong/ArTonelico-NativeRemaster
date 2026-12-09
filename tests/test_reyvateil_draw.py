"""Pinned Reyvateil full draw and phase-specific overlay suppression."""
import unittest

from menu_source_runner import run_menu_source


class ReyvateilSource(unittest.TestCase):
    def test_actual_draw_and_overlay(self):
        run_menu_source('reyvateil_draw', [
            ('reyv_draw', 0x2d4928, 0x2d4b7c),
        ], 'Reyvateil draw PASS')


if __name__ == '__main__':
    unittest.main()
