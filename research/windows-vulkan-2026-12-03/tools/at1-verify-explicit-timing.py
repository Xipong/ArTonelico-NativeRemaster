from pathlib import Path
import os
import re
import subprocess
import tempfile


shared = Path('/home/lab/agent-work-main')
checkout = shared / 'tmp/at1-dec03-submit-overlap'
root = Path(tempfile.mkdtemp(prefix='at1-title-timing-'))
environment = dict(os.environ, XDG_RUNTIME_DIR=str(root), LP_NUM_THREADS='2')
fixture_environment = environment | {
    'AT1_LINUX_WGPU_ROOT': str(shared / 'toolchains/at1-hal-target/native-pr-integration-linux-sdk'),
    'AT1_RUNTIME_ROOT': str(shared / 'tmp/at1-dec03-remove-title-timing/upstream/runtime'),
    'CXX': '/home/xipong/.local/bin/clang++',
}
subprocess.run(
    ['taskset', '-c', '0,1', str(shared / 'scripts/agent-python'), '-m', 'pytest', '-q',
     '--basetemp', str(root / 'fixture'), 'tests/test_live_submission_depth_wgpu.py'],
    cwd=checkout, env=fixture_environment, check=True,
)
fixture = root / 'fixture/test_live_submission_depths0/live-depth'
digests = set()
for enabled in (False, True):
    log = subprocess.run(
        ['taskset', '-c', '0,1', str(fixture)],
        check=True,
        capture_output=True,
        text=True,
        env=environment | {'AT1_HAL_QUEUE_TIMING': str(int(enabled))},
    )
    (root / f'hal-timing-{int(enabled)}.log').write_text(log.stdout + log.stderr)
    digests.add(re.search(r'digest=([a-f0-9]+)', log.stdout)[1])
    samples = re.findall(r'^\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)$', log.stderr, re.M)
    if enabled:
        assert len(samples) == 55 and 'begin samples=55' in log.stderr and 'end samples=55' in log.stderr
        assert [int(index) for index, _ in samples] == list(range(1, 56))
        assert all(int(ns) > 0 for _, ns in samples)
    else:
        assert not samples and '[at1-gpu-queue]' not in log.stderr
    print(f'HAL explicit timing {enabled}: {len(samples)} samples, {log.stdout.strip()}')
assert len(digests) == 1
print(f'evidence={root}')
