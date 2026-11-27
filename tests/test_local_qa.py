"""The desktop QA lane is shared across independent runs, not per temporary directory."""
import os
from pathlib import Path
import select
import subprocess
import sys

import pytest

LANE = Path(__file__).resolve().parents[1] / 'tools/local-qa'
pytestmark = pytest.mark.skipif(sys.platform != 'linux', reason='local WSL/Linux launcher')


def test_separate_workdirs_serialize_and_propagate_failure(tmp_path):
    a, b = (tmp_path / name for name in ('checkout a', 'checkout b'))
    a.mkdir()
    b.mkdir()
    env = dict(os.environ, HOME=str(tmp_path), TMPDIR=str(a), CMAKE_BUILD_PARALLEL_LEVEL='8', LP_NUM_THREADS='8')
    script = ("import os,sys;print(os.environ['CMAKE_BUILD_PARALLEL_LEVEL'],os.environ['LP_NUM_THREADS'],flush=True);"
              "sys.stdin.readline();sys.exit(7)")
    with subprocess.Popen([LANE, sys.executable, '-c', script], cwd=a, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as first:
        try:
            assert first.stdout is not None and first.stdin is not None
            assert select.select([first.stdout], [], [], 5)[0] and first.stdout.readline() == '2 2\n'
            lock = tmp_path / '.cache/ar-tonelico-qa/heavy.lock'
            assert subprocess.run(['flock', '-n', lock, 'true']).returncode == 1
            other = dict(env, TMPDIR=str(b), CMAKE_BUILD_PARALLEL_LEVEL='1', LP_NUM_THREADS='1')
            args = [LANE, sys.executable, '-c', "import os,sys;print(os.environ['CMAKE_BUILD_PARALLEL_LEVEL'],"
                    "os.environ['LP_NUM_THREADS'],sys.argv[1])", 'argument with spaces']
            with subprocess.Popen(args, cwd=b, env=other, stdout=subprocess.PIPE, text=True) as second:
                try:
                    assert second.stdout is not None
                    assert not select.select([second.stdout], [], [], 0.25)[0]
                    first.stdin.close()
                    assert first.wait(timeout=5) == 7
                    assert second.communicate(timeout=5)[0] == '1 1 argument with spaces\n'
                    assert second.returncode == 0
                finally:
                    second.kill()
        finally:
            first.kill()
