"""Bounded real render journal and independent CPU/GPU/state cadence analysis."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest
from native_fixture_build import runtime_core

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
    for(unsigned n=1;n<=(argc>1 ? 6u : 5u);++n) {
        host_presentation::VisualSample row{n,10,1,n<=2 ? 100u : n==3 ? 101u : 102u,n+5,1'000'000+n*4'000'000,
            n*4'000'000,n*4'000'000+1'000'000,n*4'000'000+2'000'000,n!=3,n==1 ? -1 : 350000,n==2 ? -1 : 150000};
        row.shown_source(n==4, 1, n==2 ? 9 : 10, n==5 ? 2 : 1, 500000);
        journal.push(row);
    }
    journal.finish(stdout);
    journal.finish(stdout); // a shutdown callback must not duplicate evidence
    std::puts("[at1-gpu-queue] submit=6 elapsed_ns=2000000");
    std::puts("[at1-gpu-queue] submit=7 elapsed_ns=3000000");
}
''')
    binary = tmp_path / 'journal'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I', str(runtime_core() / 'host'), str(source), '-o', str(binary)],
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
    assert [(r['shown_source_epoch'], r['source_ready_ns']) for r in rows] == [
        (1,500000), (1,-1), (-1,-1), (-1,-1), (1,-1)]
    assert result['source_ready_to_first_present_return']['mean_ms'] == 5.5
    assert result['source_ready_to_first_present_return']['samples'] == result['distinct_shown_sources'] == 1
    assert result['source_ready_to_first_present_coverage'] == 1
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


def test_gpu_work_charges_uploads_and_failed_presents_to_the_next_success():
    rows = [dict(output=1, source=1, submit=2, success=1, game_ns=100),
            dict(output=2, source=2, submit=4, success=0, game_ns=200),
            dict(output=3, source=2, submit=5, success=1, game_ns=300),
            dict(output=4, source=2, submit=6, success=1, game_ns=400)]
    gpu = {index: ns*1_000_000 for index,ns in enumerate([2, 1, 7, 3, 1, 2, 90], 1)}
    report = timing.gpu_work_per_present(rows, gpu)
    assert report['complete']['mean_ms'] == 16/3
    assert report['peak'] == dict(output=3, source=2, game_ns=300, first_submit=3, last_submit=5, gpu_ns=11_000_000)
    assert not report['incomplete_intervals']
    del gpu[4]
    report = timing.gpu_work_per_present(rows, gpu, (2, 2))
    assert report['incomplete_intervals'] == 1
    assert report['complete']['samples'] == 1 and report['peak']['gpu_ns'] == 2_000_000
    assert timing.gpu_work_per_present(rows[2:], gpu)['incomplete_intervals'] == 1


def test_missing_first_submission_cannot_be_replaced_by_index_zero(tmp_path):
    row = dict(output=1, source=1, submit=1, success=1, game_ns=10)
    report = timing.gpu_work_per_present([row], {0:7})
    assert not report['complete_coverage'] and report['incomplete_intervals']==1
    log=tmp_path/'invalid.log'
    log.write_text('[visual-timing] begin version=1\n'
                   '[visual-sample] output=1 source=1 epoch=1 game_ns=10 content=2 '
                   'submit=1 begin_ns=100 submitted_ns=110 returned_ns=120 success=1\n'
                   '[visual-timing] end records=1 overflow=0\n'
                   '[at1-gpu-queue] submit=0 elapsed_ns=7\n')
    with pytest.raises(ValueError,match='invalid GPU submission index'):
        timing.load(log)


def test_first_success_per_visible_token_and_epoch():
    def row(output, frame, visible_epoch, ready_ns, success=1):
        begin = output * 4_000_000
        return dict(output=output, source=frame, epoch=1, content=1, submit=output, game_ns=begin,
                    begin_ns=begin, submitted_ns=begin + 100, returned_ns=begin + 1_000_000,
                    success=success, shown_source_epoch=visible_epoch, source_ready_ns=ready_ns)

    rows = [row(1, 7, -1, -1, 0), row(2, 7, -1, -1), row(3, 7, 1, 1_000_000),
            row(4, 7, 1, 1_000_000), row(5, 8, 1, -1), row(6, 8, 1, 16_000_000),
            row(7, 7, 2, 20_000_000), row(8, 0, -1, -1)]
    summary = timing.summarize(rows, {})
    assert summary['distinct_shown_sources'] == 3
    gaps = summary['distinct_source_present_gaps']
    assert (gaps['samples'], gaps['p95_ms']) == (1, 8)
    rows[3]['content'] = 999  # a different interpolated image of the same source
    assert timing.summarize(rows, {})['distinct_source_present_gaps'] == gaps
    assert summary['source_ready_to_first_present_coverage'] == pytest.approx(2 / 3)
    latency = summary['source_ready_to_first_present_return']
    assert (latency['samples'], latency['mean_ms'], latency['max_ms']) == (2, 10.5, 12)
    assert timing.distribution(list(range(1000)))['p999_ms'] == 998


def test_transition_counts_its_first_visible_tick_and_intervening_gpu_work():
    def row(source, submit, tick, success=1):
        return dict(source=source, shown_source_epoch=1 if success else -1, submit=submit, success=success,
                    game_ns=tick * 1_000_000, returned_ns=(tick + 2) * 1_000_000,
                    submitted_ns=(tick + 1) * 1_000_000, source_ready_ns=3_000_000)

    rows = [row(3096, 10, 4), row(3097, 11, 6, 0), row(3097, 13, 14), row(3098, 15, 19)]
    gpu = {11: 2_000_000, 12: 7_000_000, 13: 1_000_000, 14: 3_000_000}
    report = timing.summarize_transition(rows, gpu, 3097)
    assert (report['last_before_source'], report['first_after_source']) == (3096, 3097)
    assert report['present_gap_ms'] == 10
    assert report['source_ready_to_present_return_ms'] == 13
    assert report['first_after_gpu_ms'] == 1
    assert report['intervening_gpu_submissions'] == [{'submission': 11, 'elapsed_ms': 2},
                                                      {'submission': 12, 'elapsed_ms': 7}]
    assert timing.summarize_transition(rows[:2] + rows[3:], gpu, 3097)['first_after_source'] == 3098
    window = timing.queue_window(rows, gpu, 3097, 3098)
    assert (window['first_submission'], window['last_submission'], window['timed_submissions']) == (11, 15, 4)
    assert window['heaviest'][0] == dict(submission=12, elapsed_ms=7, next_shown_source=3097,
                                         next_shown_submit=13, next_shown_game_ns=14_000_000, presented=False)
    assert window['all_queue']['max_ms'] == 7
    assert window['other_queue']['samples'] == 3
    assert timing.queue_window(rows, gpu, 3100, 3200) is None
    with pytest.raises(ValueError, match='epochs'):
        timing.queue_window([rows[0], rows[2], dict(rows[3], shown_source_epoch=2)], gpu, 3097, 3098)
    with pytest.raises(ValueError, match='single epoch'):
        timing.summarize_transition([rows[0], dict(rows[2], shown_source_epoch=2)], gpu, 3097)


@pytest.mark.parametrize('version,extra', [
    (1, ''), (2, ' thread_cpu_ns=4'), (3, ' thread_cpu_ns=4 native_record_cpu_ns=6')])
def test_older_journals_leave_source_evidence_absent(tmp_path, version, extra):
    path = tmp_path / 'native.log'
    line = ('[visual-sample] output=1 source=10 epoch=1 game_ns=10 content=100 submit=1 '
            'begin_ns=100 submitted_ns=200 returned_ns=300 success=1' + extra)
    path.write_text(f'[visual-timing] begin version={version}\n{line}\n[visual-timing] end records=1 overflow=0\n')
    rows, gpu = timing.load(path)
    report = timing.summarize(rows, gpu)
    assert report['distinct_shown_sources'] is None
    assert report['distinct_source_present_gaps'] is None
    assert report['source_ready_to_first_present_return'] is None
    assert report['source_ready_to_first_present_coverage'] is None

@pytest.mark.parametrize('success,source,epoch,ready', [(0,7,1,-1), (1,0,1,-1), (1,7,-1,80), (1,7,1,150)])
def test_journal_rejects_inconsistent_source_evidence(tmp_path, success, source, epoch, ready):
    path = tmp_path / 'native.log'
    path.write_text(f'[visual-timing] begin version=4\n[visual-sample] output=1 source={source} '
                    f'epoch=1 game_ns=10 content=100 submit=1 begin_ns=100 submitted_ns=200 returned_ns=300 '
                    f'success={success} thread_cpu_ns=4 native_record_cpu_ns=6 shown_source_epoch={epoch} '
                    f'source_ready_ns={ready}\n[visual-timing] end records=1 overflow=0\n')
    with pytest.raises(ValueError, match='source receipt'):
        timing.load(path)


def test_present_report_preserves_reuse_and_rejects_gaps_on_request(tmp_path):
    path = tmp_path / 'native.log'
    report_path = tmp_path / 'result.json'
    journal = '[visual-timing] begin version=1\n'
    for i, index in enumerate((2, 4, 5), 1):
        journal += (f'[visual-sample] output={i} source={i+9} epoch=1 game_ns={i*10} content=2 '
                    f'submit={index} begin_ns={i*100} submitted_ns={i*100+10} returned_ns={i*100+20} success=1\n')
    journal += '[visual-timing] end records=3 overflow=0\n'
    submits = ('[visual-gpu-submit] output=1 submit=2 game_ns=10 epoch=1 scene_reused=1\n'
               '[visual-gpu-submit] output=2 submit=4 game_ns=20 epoch=1 scene_reused=0\n'
               '[visual-gpu-submit] output=3 submit=5 game_ns=30 epoch=2 scene_reused=0\n')
    queue = ''.join(f'[at1-gpu-queue] submit={i} elapsed_ns=1000000\n' for i in (1, 2, 4, 5))
    path.write_text(submits+queue+journal)
    rows, gpu = timing.load(path)
    report = timing.gpu_work_per_present(rows, gpu)
    assert report['presents_by_scene_receipt'] == {'reused': 1, 'not_reused': 1, 'unknown': 1}
    assert report['incomplete_intervals'] == 1 and not report['complete_coverage']
    cmd = [
        sys.executable, str(ROOT / 'tools/compare_visual_timing.py'),
        '--before', str(path), '--after', str(path), '--output', str(report_path),
        '--range', '11:12', '--require-complete-gpu-work',
    ]
    failed = subprocess.run(cmd, capture_output=True, text=True)
    assert failed.returncode == 2 and 'Incomplete GPU work coverage' in failed.stderr
    assert report_path.is_file()
    path.write_text(submits+queue+'[at1-gpu-queue] submit=3 elapsed_ns=1000000\n'+journal)
    subprocess.run(cmd, check=True, capture_output=True, text=True)


def test_boot_receipt_does_not_add_parallel_work_or_call_a_repeat_a_shown_source(tmp_path):
    path = tmp_path / 'native.log'
    marks = ('[boot-profile] stage=host-enter ns=1000000\n'
             '[boot-profile] stage=mount-prepared ns=2000000\n'
             '[boot-profile] stage=graphics-attached ns=4000000\n'
             '[boot-profile] stage=story-prepare-end ns=5000000\n'
             '[boot-profile] stage=mount-ready ns=5000000\n'
             '[boot-profile] stage=graphics-ready ns=6000000\n'
             '[boot-profile] stage=ee-boot ns=7000000\n')
    path.write_text(marks)
    rows = [dict(output=1, success=0, returned_ns=8000000),
            dict(output=2, success=1, returned_ns=9000000, shown_source_epoch=-1, source=1),
            dict(output=3, success=1, returned_ns=10000000, shown_source_epoch=1, source=2),
            dict(output=4, success=1, returned_ns=17000000, shown_source_epoch=1, source=5)]
    report = timing.boot_timing(path, rows, (4, 6))
    assert report['host_to_stage_ms']['ee-boot'] == 6
    assert report['host_to_first_present_return_ms'] == 8
    assert report['first_shown_in_range'] == dict(source=5, epoch=1, host_to_return_ms=16)
    assert timing.boot_timing(path, rows, (1, 1))['first_shown_in_range'] is None
    for bad in (marks[marks.index('\n')+1:], marks + marks, marks.replace('7000000', '12000000')):
        path.write_text(bad)
        with pytest.raises(ValueError, match='boot profile'):
            timing.boot_timing(path, rows, None)
