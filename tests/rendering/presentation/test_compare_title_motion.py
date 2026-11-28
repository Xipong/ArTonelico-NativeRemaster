"""Acceptance gate for actual title material upload counters."""
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
from compare_title_motion import resident_title_uploads


def row(id_, uploads=1, fills=1, reads=10):
    return (f'[native-title-io] material={id_} host_uploads={uploads} '
            f'resident_fills={fills} resident_reads={reads}\n')


def test_resident_title_upload_witness_records_gpu_reuse():
    assert resident_title_uploads(row(1) + row(2, reads=0), 2) == [
        {'id': 1, 'host_uploads': 1, 'resident_fills': 1, 'resident_reads': 10},
        {'id': 2, 'host_uploads': 1, 'resident_fills': 1, 'resident_reads': 0}]


@pytest.mark.parametrize('log,n', [('', 1), (row(1), 2), (row(1)*2, 2),
                                  (row(1, uploads=2), 1), (row(1, fills=2), 1),
                                  (row(1, reads=0), 1), (row(1), 17)])
def test_title_cache_incomplete_or_repeated_upload_is_not_accepted(log, n):
    with pytest.raises(ValueError, match='title cache witness'):
        resident_title_uploads(log, n)
