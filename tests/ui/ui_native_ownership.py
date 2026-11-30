"""Check that exported UI sources resolve their delivered dependencies."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_header_delivery import check_resource_header


def assert_exported_native_sources(*filenames: str) -> None:
    for filename in filenames:
        check_resource_header(filename)
