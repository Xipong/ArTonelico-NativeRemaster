"""Pinned Gallery compaction, navigation and visible/hidden overlay draw paths."""
import unittest

from menu_source_runner import run_menu_source


class GallerySource(unittest.TestCase):
    def test_actual_map_navigation_overlay(self):
        run_menu_source('gallery_source', [
            ('gallery_map', 0x2d7128, 0x2d7250),
            ('gallery_update', 0x2d7424, 0x2d75f4),
            ('gallery_draw', 0x2d7340, 0x2d73e0),
        ], 'Gallery source PASS', table=(0x896b70, 720))


if __name__ == '__main__':
    unittest.main()
