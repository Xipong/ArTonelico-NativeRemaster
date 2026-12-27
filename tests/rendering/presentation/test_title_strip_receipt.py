"""A successful runner exit is insufficient without actual strip coverage."""
import json

import pytest

from run_title_strip_sampling_vulkan import parse_results


def rows():
    return [dict(extent=[w, h], linear=linear, clamp=clamp, mirrored_v=mirrored,
                 scissor=mirrored, pixels=w*h, bad_pixels_before=101,
                 bad_pixels_after=0, max_rgba_error_after=0, interior_byte_identical=True)
            for w,h,mirrored in ((1924,1436,False),(2557,1439,False),(1280,896,True))
            for linear in (False,True) for clamp in ((False,) if mirrored else (False,True))]


def report(cases):
    return 'TEST ADAPTER\n' + '\n'.join(map(json.dumps, cases))


def test_full_strip_receipt():
    result = rows()
    assert parse_results(report(result)) == ('TEST ADAPTER', result)


@pytest.mark.parametrize('bad', [
    [], rows()[:-1], [*rows(), rows()[0]],
    [rows()[0] | {'pixels': 0}, *rows()[1:]],
    [rows()[0] | {'bad_pixels_before': 0}, *rows()[1:]],
    [rows()[0] | {'bad_pixels_after': 1}, *rows()[1:]],
    [rows()[0] | {'interior_byte_identical': False}, *rows()[1:]],
])
def test_incomplete_or_failed_strip_receipt(bad):
    with pytest.raises(ValueError):
        parse_results(report(bad))
