from argparse import Namespace
from subprocess import CompletedProcess
from unittest.mock import patch

import pytest

from benchmark_native_qhd_draw import run


@pytest.mark.parametrize('sample', ['nan 2 0', '1 inf 0', '1 2 nan', '1 2 inf', '1 2', '1 2 3 4'])
def test_invalid_batch_cannot_enter_benchmark_report(tmp_path, sample):
    stdout = f'ADAPTER fixture\nTEXTURE hash0={"0"*16} hash7={"0"*16}\nSTARTUP 1 0 2\nSAMPLE {sample}\n'.encode()
    args = Namespace(warmup=0, samples=1, platform='linux', software_vulkan=False, vulkan_icd=None)
    with patch('benchmark_native_qhd_draw.subprocess.run', return_value=CompletedProcess([], 0, stdout, b'')):
        with pytest.raises(RuntimeError, match='invalid benchmark output'):
            run(tmp_path/'fixture', args, 'test')


def test_finite_batch_enters_benchmark_report(tmp_path):
    stdout = f'ADAPTER fixture\nTEXTURE hash0={"0"*16} hash7={"0"*16}\nSTARTUP 1 0 2\nSAMPLE 1 2 0\n'.encode()
    args = Namespace(warmup=0, samples=1, platform='linux', software_vulkan=False, vulkan_icd=None)
    with patch('benchmark_native_qhd_draw.subprocess.run', return_value=CompletedProcess([], 0, stdout, b'')):
        assert run(tmp_path/'fixture', args, 'test')['batch_ms'] == [[1, 2, 0]]
