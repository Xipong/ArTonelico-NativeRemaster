import os
from pathlib import Path
import shlex
import subprocess


ROOT = Path(__file__).resolve().parents[3]


def test_late_hitches_keep_preceding_active_and_following_operations(tmp_path):
    source = tmp_path / 'history.cpp'
    source.write_text(r'''
#include "ps2/at1_hitch_history.hpp"

using namespace ps2::hitch_history;

int main() {
    History &trace = history();
    const Time base{10s};
    for (unsigned frame = 1; frame <= 5000; ++frame) {
        const auto now = base + frame * 16ms;
        trace.mark("ordinary-traffic", "window", frame, 0, 0, now);
        trace.observe(Counter::ee, frame, now, 50ms);
        trace.observe(Counter::original_ack, frame, now, 50ms);
    }

    const auto now = base + 5000 * 16ms;
    trace.mark("submission-index", "source-post", 5001, 20004, 2, now + 9ms);
    const auto slot = trace.begin("acquire", "acquire-worker", 5001, 7001, 5, now + 10ms);
    trace.observe(Counter::ee, 5001, now + 65ms, 50ms);
    trace.end(slot, now + 72ms, 0ms);
    trace.observe(Counter::original_ack, 5001, now + 73ms, 50ms);
    trace.mark("source-enqueue", "ee", 5002, 0, 0, now + 82ms);
    trace.mark("outside-context", "window", 5007, 0, 0, now + 300ms);
    trace.write(stdout);
}
''')
    binary = tmp_path / 'history'
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I', str(ROOT / 'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=30)
    lines = subprocess.run([binary], check=True, capture_output=True, text=True, timeout=10).stdout.splitlines()

    assert 'phase=submission-index route=source-post frame=5001 a=20004 b=2' in '\n'.join(lines)
    assert 'phase=ee-gap route=ee frame=5001' in '\n'.join(lines)
    assert 'phase=original-ack-gap route=present frame=5001' in '\n'.join(lines)
    assert 'phase=source-enqueue route=ee frame=5002' in '\n'.join(lines)
    assert not any('phase=outside-context' in line or 'frame=1000 ' in line for line in lines)
    acquire = [dict(word.split('=', 1) for word in line.split()[1:]) for line in lines
               if 'phase=acquire route=acquire-worker frame=5001' in line]
    open_span, closed_span = acquire
    assert open_span['span'] == closed_span['span'] != '0'
    assert open_span['begin'] == closed_span['begin'] == '90010000000'
    assert open_span['end'] == '0'
    assert closed_span['end'] == '90072000000'
    assert lines[-1].startswith('[at1-hitch-history] windows=1 windows_omitted=0 active_omitted=0')
