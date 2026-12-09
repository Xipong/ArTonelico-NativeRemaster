"""Pinned Reyvateil option popup and original nested dispatch branches."""
import unittest

from menu_source_runner import run_menu_source


class ReyvateilSource(unittest.TestCase):
    def test_actual_option_initializer_and_dispatch(self):
        run_menu_source('reyvateil_child_source', [
            ('child_initialize', 0x2d4f18, 0x2d4fe8),
            ('child_update', 0x2d4fe8, 0x2d5110),
        ], 'Reyvateil child source PASS', table=(0xa3ad50, 12))


if __name__ == '__main__':
    unittest.main()
