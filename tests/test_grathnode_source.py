"""Pinned Grathnode category/list/detail routing and complete draw callback."""
import unittest

from menu_source_runner import run_menu_source


class GrathnodeSource(unittest.TestCase):
    def test_actual_category_list_detail_routing(self):
        run_menu_source('grathnode_source', [
            ('grath_init', 0x2d658c, 0x2d6620),
            ('grath_activate', 0x2d66b4, 0x2d66f0),
            ('grath_update', 0x2d66f0, 0x2d685c),
            ('grath_draw', 0x2d663c, 0x2d66b4),
        ], 'Grathnode source PASS')


if __name__ == '__main__':
    unittest.main()
