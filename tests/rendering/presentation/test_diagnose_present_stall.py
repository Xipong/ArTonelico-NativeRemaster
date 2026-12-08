"""Present wall intervals and GPU execution are separately attributed by receipt."""
import io
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
from diagnose_present_stall import load, native_present_spans, stamp_vulkan, summarize_stalls


def receipt(output, source, submit, begin, sent, returned, *, success=1, shown=1):
    return (
        f'[visual-sample] output={output} source={source} epoch=1 game_ns=0 '
        f'content=0 submit={submit} begin_ns={begin} submitted_ns={sent} returned_ns={returned} '
        f'success={success} thread_cpu_ns=-1 native_record_cpu_ns=-1 shown_source_epoch={shown} source_ready_ns=-1'
    )


def test_joins_one_native_submission_and_keeps_three_clocks_distinct(tmp_path):
    log = tmp_path / 'native.log'
    lines = [
        receipt(1, 100, 4, 10, 20, 40),
        receipt(2, 101, 5, 50, 60, 90, success=0, shown=-1),
        receipt(3, 104, 8, 100, 120, 420),
    ]
    traces = [
        '[at1-gpu-queue] submit=7 elapsed_ns=111',
        '130 [at1-vulkan-trace] begin vkQueuePresentKHR image=1 slot=0 submission=8 repeated=false',
        '410 [at1-vulkan-trace] end vkQueuePresentKHR result=Ok(false)',
        '[at1-gpu-queue] submit=8 elapsed_ns=250',
    ]
    log.write_text('\n'.join([*traces, '[visual-timing] begin version=4', *lines,
                                 '[visual-timing] end records=3 overflow=0'])+'\n')
    rows, gpu = load(log)
    assert summarize_stalls(rows, gpu, native_present_spans(traces), first=101, last=104) == [{
        'source': 104, 'output': 3, 'epoch': 1, 'submit': 8,
        'since_previous_present_return_ns': 380,
        'host_begin_to_submit_ns': 20, 'host_submit_to_present_return_ns': 300,
        'gpu_timestamp_span_ns': 250, 'present_trace_reader_span_ns': 280,
    }]


def test_interleaved_and_repeated_native_calls_do_not_forge_joins():
    traces = [
        '110 [at1-vulkan-trace] begin vkQueuePresentKHR submission=9',
        '130 [at1-vulkan-trace] begin vkQueuePresentKHR submission=10',
        '190 [at1-vulkan-trace] end vkQueuePresentKHR result=Ok(false)',
        '205 [at1-vulkan-trace] end vkQueuePresentKHR result=Ok(false)',
        '221 [at1-vulkan-trace] begin vkQueuePresentKHR submission=11',
        '231 [at1-vulkan-trace] end vkQueuePresentKHR result=Ok(false)',
        '252 [at1-vulkan-trace] begin vkQueuePresentKHR submission=11',
        '262 [at1-vulkan-trace] end vkQueuePresentKHR result=Ok(false)',
        '271 [at1-vulkan-trace] begin vkQueuePresentKHR submission=12',
    ]
    assert native_present_spans(traces) == {11: None}


def test_overflowed_visual_journal_cannot_be_used(tmp_path):
    log = tmp_path / 'native.log'
    log.write_text('\n'.join(['[visual-timing] begin version=4', receipt(1, 100, 1, 10, 20, 40),
                             '[visual-timing] end records=1 overflow=1'])+'\n')
    with pytest.raises(ValueError, match='overflowed'):
        load(log)


def test_trace_stamper_preserves_other_receipts_and_line_bytes():
    sink = io.BytesIO()
    stamp_vulkan([b'\xff ordinary\n', b'[at1-vulkan-trace] begin\n'], sink, lambda: 25)
    assert sink.getvalue() == b'\xff ordinary\n25 [at1-vulkan-trace] begin\n'
