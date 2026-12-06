import json
import subprocess
import tempfile
import struct
import sys
from pathlib import Path

import pytest

TOOL = Path(__file__).resolve().parents[3] / 'tools/measure_field_input_response.py'


def bits(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def frame_qpc(frame):
    return frame * 100_000 + 600_005


def capture():
    log = []
    presents = ['ProcessID,SwapChainAddress,QPCTime,Dropped,MsUntilDisplayed']
    for frame in range(2, 9):
        qpc = frame_qpc(frame)
        log.extend([
            f'[source-clock] frame={frame} phase=attempt stamp_ns={qpc*100} cap_ns={qpc*100} now_ns={qpc*100}',
            f'[at1-tail] kind=present frame={frame} a=0 b=0 begin={(qpc-5)*100} end={(qpc+5)*100}',
            f'[native-source-ack] frame={frame} nanoseconds={(qpc+8)*100}',
        ])
        presents.append(f'42,0xab,{qpc},0,1.2')
    event_qpc = 1_050_001
    entries = [
        ('sdl', event_qpc, 5, 644, 100, 200, 1, 25, 0),
        ('dispatch', event_qpc, 5, 4, 91, 100, 200, 1, 0),
        ('goal', 5, 4, 91, 100, 200, 5, 1_060_001, 1),
        ('sweep', 5, 1_070_001, bits(10), bits(20), bits(12), bits(20), 0, 0),
    ]
    for frame in range(3, 8):
        anchor_x = 10 if frame < 6 else 12
        entries.append(('world', frame, 77, 89, bits(anchor_x), bits(20), 99, frame, 0))
    log.append(f'[input-qa] pid=42 qpc_hz=10000000 count={len(entries)} overflow=0')
    log += [f'[input-qa-{tag}] '+' '.join(str(v) for v in fields) for tag, *fields in entries]
    etw = ['qpc,status,events_lost,logging_buffers_lost,realtime_buffers_lost',
           '750000,0,0,0,0', '1500000,0,0,0,0']
    return log, presents, etw


def report(log, presents, etw, visibility=None, origin='physical-mouse', bindings=None, error=None):
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory)
        args = [sys.executable, TOOL, '--expect-pid', '42', '--swapchain', '0xab', '--origin', origin]
        inputs = {'native-log': log, 'presents': presents}
        if bindings is None:
            args.extend(['--tail-range', '3', '7'])
            inputs['etw-session'] = etw
        else:
            inputs['bindings'] = bindings
        if visibility:
            inputs['visibility'] = [json.dumps(visibility)]
        for key, lines in inputs.items():
            path = base / key
            path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            args.extend(['--' + key, path])
        proc = subprocess.run(args, text=True, capture_output=True, timeout=15)
        if error:
            assert proc.returncode != 0
            assert error in proc.stderr
        else:
            assert proc.returncode == 0, proc.stderr
            return json.loads(proc.stdout)


def test_actual_dequeue_to_visible_displacement_and_prebound_equivalence():
    log, presents, etw = capture()
    visibility = {frame_qpc(6): 'moved'}
    result = report(log, presents, etw, visibility)
    assert result['trials'][0]['outcome'] == 'first_visible_movement'
    assert result['trials'][0]['reacting_source'] == 6
    assert result['trials'][0]['lower_ms'] == result['trials'][0]['upper_ms'] == pytest.approx(16.2004)
    assert 'initial_source=2' in result['source_binding'][0]
    assert report(log, presents, etw, visibility, bindings=result['source_binding']) == result


def test_draw_without_visibility_has_no_visible_latency_claim():
    result = report(*capture(), origin='injected-os')
    assert result['input_origin_attested_by_operator'] == 'injected-os'
    row = result['trials'][0]
    assert row['outcome'] == 'displayed_pose_without_visibility_witness'
    assert row['displayed_pose_ms'] == pytest.approx(16.2004)
    assert 'upper_ms' not in row


def test_earlier_unknown_is_a_bound_and_witness_can_rule_it_out():
    log, presents, etw = capture()
    log = [line.replace('[input-qa-world] 5 ', '[input-qa-world] 55 ') for line in log]
    result = report(log, presents, etw, {frame_qpc(6): 'moved'})['trials'][0]
    assert result['outcome'] == 'bounded_visible_movement'
    assert result['earliest_candidate_source'] == 5
    assert result['lower_ms'] == pytest.approx(6.2004)
    visibility = {frame_qpc(5): 'stationary_or_hidden', frame_qpc(6): 'moved'}
    assert report(log, presents, etw, visibility)['trials'][0]['outcome'] == 'first_visible_movement'


def test_dropped_source_is_not_the_endpoint():
    log, presents, etw = capture()
    presents = [line.replace(f'{frame_qpc(6)},0,1.2', f'{frame_qpc(6)},1,NA') for line in presents]
    row = report(log, presents, etw, {frame_qpc(7): 'moved'})['trials'][0]
    assert row['outcome'] == 'first_visible_movement'
    assert row['reacting_source'] == 7


def test_click_without_accepted_dispatch_has_no_motion_receipt():
    log, presents, etw = capture()
    log = [line.replace('91 100 200 1 0', '91 100 200 0 0') if line.startswith('[input-qa-dispatch]') else line
           for line in log]
    assert report(log, presents, etw)['trials'][0]['outcome'] == 'no_unique_accepted_dispatch'


def test_source_pulse_without_sdl_dequeue_cannot_be_measured_as_a_click():
    log, presents, etw = capture()
    log = [line.replace('count=9', 'count=8') for line in log if not line.startswith('[input-qa-sdl]')]
    report(log, presents, etw, error='actual SDL LMB dequeues')


def test_touch_emulation_is_not_a_physical_mouse_trial():
    log, presents, etw = capture()
    log = [line.rsplit(' ', 1)[0]+' 4294967295' if line.startswith('[input-qa-sdl]') else line for line in log]
    assert report(log, presents, etw)['trials'][0]['outcome'] == 'touch_emulated_mouse'


@pytest.mark.parametrize('bad_capture, message', [
    ('scope', 'one unique OS Present_Start'), ('loss', 'zero-loss ETW coverage'),
    ('incomplete', 'missing original admission'), ('extra', 'cover every target Present'),
    ('unknown', 'unresolved or contradictory display outcomes'),
])
def test_incomplete_present_evidence_is_rejected(bad_capture, message):
    log, presents, etw = capture()
    if bad_capture == 'scope':
        presents.append(f'42,0xab,{frame_qpc(5)+1},0,1.2')
    elif bad_capture == 'loss':
        etw[-1] = '1500000,0,0,0,1'
    elif bad_capture == 'incomplete':
        log = [line for line in log if not line.startswith('[native-source-ack] frame=5 ')]
    elif bad_capture == 'extra':
        presents.append(f'42,0xab,{frame_qpc(5)+100},0,1.2')
    else:
        presents = [line.replace(f'{frame_qpc(6)},0,1.2', f'{frame_qpc(6)},0,NA') for line in presents]
    report(log, presents, etw, error=message)
