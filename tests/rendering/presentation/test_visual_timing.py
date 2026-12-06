"""Bounded real render journal and independent CPU/GPU/state cadence analysis."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('compare_visual_timing', ROOT / 'tools/compare_visual_timing.py')
timing = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(timing)


def test_real_journal_keeps_repeats_failures_and_overflow_explicit(tmp_path):
    source = tmp_path / 'journal.cpp'
    source.write_text(r'''
#include "visual_timing.hpp"
#include <cstdio>
int main(int argc,char **) {
    host_presentation::VisualJournal<5> journal;
    // Same source can produce multiple poses; an unchanged source/token or
    // failed Present is not evidence that a different image became visible.
    for(unsigned n=1;n<=(argc>1 ? 6u : 5u);++n)
        journal.push({n,10,1,n<=2 ? 100u : n==3 ? 101u : 102u,n+5,1'000'000+n*4'000'000,
            n*4'000'000,n*4'000'000+1'000'000,n*4'000'000+2'000'000,n!=3,n==1 ? -1 : 350000,n==2 ? -1 : 150000});
    journal.finish(stdout);
    journal.finish(stdout); // a shutdown callback must not duplicate evidence
    std::puts("[at1-gpu-queue] submit=6 elapsed_ns=2000000");
    std::puts("[at1-gpu-queue] submit=7 elapsed_ns=3000000");
}
''')
    binary = tmp_path / 'journal'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I', str(ROOT / 'upstream/runtime/host'), str(source), '-o', str(binary)],
                   check=True, timeout=30)
    log = tmp_path / 'native.log'
    log.write_text(subprocess.check_output([binary], text=True))
    rows, gpu = timing.load(log)
    result = timing.summarize(rows, gpu)
    assert result['outputs'] == 5
    assert result['successful_presents'] == 4
    assert result['failed_presents'] == 1
    assert result['render_cpu_wall']['p99_ms'] == 1
    assert result['gpu_render']['mean_ms'] == 2.5
    assert result['gpu_coverage'] == .4
    assert result['present_gaps']['max_ms'] == 8
    assert result['changed_visual_states'] == 2
    assert result['unchanged_visual_states'] == 2
    assert result['changed_visual_state_gaps']['max_ms'] == 12
    assert result['physical_display_latency'] is None
    assert result['render_thread_cpu']['p95_ms'] == .35
    assert result['render_thread_cpu_coverage'] == .8
    assert result['native_record_thread_cpu']['p95_ms'] == .15
    assert result['total_record_cpu']['p95_ms'] == .5
    assert result['total_record_cpu_coverage'] == .6
    log.write_text(subprocess.check_output([binary, 'overflow'], text=True))
    with pytest.raises(ValueError, match='overflowed'):
        timing.load(log)


def test_unknown_visual_inputs_and_epoch_reset_never_become_fake_motion():
    def row(output, content, epoch=1):
        return dict(zip(timing.FIELDS, (output, 50, epoch, output*4_000_000, content,
            output, output*4_000_000, output*4_000_000+1_000_000, output*4_000_000+2_000_000, 1)))
    rows = [row(1, 200), row(2, 0), row(3, 200), row(4, 200), row(5, 200, 2)]
    result = timing.summarize(rows, {})
    assert result['unknown_visual_states'] == 1
    assert result['changed_visual_states'] == 3
    assert result['changed_visual_state_gaps']['samples'] == 1
    assert result['changed_visual_state_gaps']['max_ms'] == 8
    assert result['gpu_render'] is None


@pytest.mark.parametrize('bad', ['truncated', 'duplicate', 'clock', 'count'])
def test_visual_evidence_refuses_incomplete_or_reordered_rows(tmp_path, bad):
    line = '[visual-sample] output=1 source=10 epoch=1 game_ns=10 content=100 submit=1 begin_ns=100 submitted_ns=200 returned_ns=300 success=1\n'
    text = '[visual-timing] begin version=1\n'+line+'[visual-timing] end records=1 overflow=0\n'
    if bad == 'truncated':
        text = text.split('[visual-timing] end')[0]
    elif bad == 'duplicate':
        text = text.replace(line, line+line).replace('records=1', 'records=2')
    elif bad == 'clock':
        text = text.replace('submitted_ns=200', 'submitted_ns=99')
    else:
        text = text.replace('records=1', 'records=2')
    log = tmp_path / 'native.log'
    log.write_text(text)
    with pytest.raises(ValueError):
        timing.load(log)
