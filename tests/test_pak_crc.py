"""Actual PAK CRC equivalence/tails; standalone console, never launches the game."""
import json
import os
from pathlib import Path
import subprocess

import pytest

P = Path(__file__).resolve().parents[1]
W = Path('/home/xipong/agent-work-main')
WCXX = W / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


@pytest.mark.parametrize('platform', ['linux-ubsan', 'windows'])
def test_ieee_crc_equivalence_alignment_tails_and_first_use(tmp_path, platform):
    if not os.environ.get('AGENT_OUT_DIR'):
        pytest.fail('run under agent-storage')
    exe = tmp_path / ('crc.exe' if platform == 'windows' else 'crc')
    env = os.environ.copy()
    if platform == 'windows':
        if not WCXX.is_file():
            pytest.skip('existing native Windows compiler not available')
        env['TEMP'] = env['TMP'] = win(tmp_path)
        env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':')
                                  if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
        cmd = [str(WCXX), '-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror',
               '-I' + win(P / 'native'), win(P / 'tests/pak_crc_test.cpp'), '-o', win(exe)]
    else:
        cmd = ['g++', '-std=c++20', '-O2', '-pthread', '-fsanitize=undefined', '-fno-sanitize-recover=all',
               '-Wall', '-Wextra', '-Werror', '-I' + str(P / 'native'),
               str(P / 'tests/pak_crc_test.cpp'), '-o', str(exe)]
    result = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    exe.chmod(0o700)
    result = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report == {'ieee_cases': 2772, 'concurrent_first_use': 8, 'guard_page_tails': 65}
