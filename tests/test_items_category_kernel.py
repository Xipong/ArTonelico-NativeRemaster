"""Exercise the retail Items category setter through the production kernel."""
import unittest

import pytest

from items_kernel_sources import run_items_selector


@pytest.mark.usefixtures('raw_aot')
class CategoryKernel(unittest.TestCase):
    def test_category_setter(self):
        run_items_selector('category')


if __name__ == '__main__':
    unittest.main()
