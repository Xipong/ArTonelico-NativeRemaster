"""Exercise the retail Items confirmation setter through the production kernel."""
import unittest

import pytest

from items_kernel_sources import run_items_selector


@pytest.mark.usefixtures('raw_aot')
class ConfirmationKernel(unittest.TestCase):
    def test_confirmation_setter(self):
        run_items_selector('confirmation')


if __name__ == '__main__':
    unittest.main()
