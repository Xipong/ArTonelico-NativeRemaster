#!/usr/bin/env python3
"""Local bounded ADXT evidence summary; never uploads or prints raw memory/PCM."""
import argparse
import json
from pathlib import Path

ELF_SHA256 = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"
LIMIT = 9 * 1024 * 1024
CONTROL = {'start': 0x3AA378, 'stop': 0x3A7968, 'pause': 0x3A96B0,
           'volume': 0x3A8770, 'loop_flag': 0x3A9428}
POLL = {'status': 0x3A7A74, 'time': 0x3A7E0C, 'sample_count': 0x3A81C4,
        'completed': 0x3A913C, 'loop_count': 0x3A93DC}

def track_timelines(events, loss, include_cue_witnesses=False):
    """Correlate original observations, never authorize a second playback clock."""
    pending, active, awaiting_stop_return, rows = {}, {}, {}, []
    previous_ordinal = -1
    control_loss = bool(loss.get('control_capacity_dropped', 0))
    def issue(row, text):
        if text not in row['issues']: row['issues'].append(text)
    def snapshot(event, handle):
        h = event.get('argument_handle', {})
        raw = h.get('raw_hex', '')
        if h.get('address') != handle or not h.get('readable') or not isinstance(raw, str) or len(raw) != 400:
            return None
        try: return bytes.fromhex(raw)
        except ValueError: return None
    for e in events:
        ordinal, pc = e['ordinal'], e['pc']
        if type(ordinal) is not int or ordinal <= previous_ordinal:
            raise ValueError('events must have strictly increasing ordinals')
        previous_ordinal = ordinal
        r = e.get('registers_u32', [])
        if len(r) != 32 or any(type(v) is not int or not 0 <= v <= 0xffffffff for v in r):
            raise ValueError('invalid register snapshot')
        if pc == CONTROL['start']:
            handle = r[4]
            awaiting_stop_return.pop(handle, None)
            old = active.pop(handle, None)
            if old: old['ended_by'] = 'handle_reused'
            pending[handle] = (r[5], r[6], ordinal)
            continue
        if pc == 0x3aa4a8:
            handle = r[16]; start = pending.pop(handle, None)
            raw = snapshot(e, handle)
            if not start or raw is None or raw[1] != 1 or (r[17], r[18]) != start[:2]:
                continue
            row = {'generation': len(rows)+1, 'archive': start[0], 'member': start[1],
                   'start_ordinal': start[2], 'success_ordinal': ordinal,
                   'time_polls': 0, 'first_time': None, 'last_time': None,
                   'time_witnesses': [], 'stop_ordinal': None, 'stop_return_ordinal': None,
                   'first_clock': None, 'last_clock': None, 'controls': [],
                   'issues': [], 'ended_by': 'capture_end',
                   'playback_synchronized': False, 'replacement_allowed': False}
            if control_loss: issue(row, 'control_events_lost')
            rows.append(row); active[handle] = row
            continue
        if pc == 0x3aa3ac:
            pending.pop(r[16], None) # unsuccessful/unfinished start
            continue
        if pc == CONTROL['stop']:
            handle = r[4]
            if handle in pending and r[31] == 0x3aa408: continue
            pending.pop(handle, None)
            row = active.pop(handle, None)
            awaiting_stop_return.pop(handle, None)
            if row:
                row['ended_by'] = 'stop'
                row['stop_ordinal'] = ordinal
                awaiting_stop_return[handle] = row
            continue
        if pc == 0x3a7984:
            handle = r[16]
            row = awaiting_stop_return.pop(handle, None)
            if row is not None and snapshot(e, handle) is not None:
                row['stop_return_ordinal'] = ordinal
            continue
        name = next((name for name in ('pause', 'volume', 'loop_flag') if CONTROL[name] == pc), None)
        row = active.get(r[4] if name else r[16])
        if row is None: continue
        if name:
            row['controls'].append({'ordinal': ordinal, 'kind': name, 'value_u32': r[5]})
            continue
        if pc != POLL['time']: continue
        raw = snapshot(e, r[16]); time = e.get('time_outputs')
        if raw is None or raw[1] not in (3, 4):
            issue(row, 'time_poll_without_active_handle'); continue
        if not isinstance(time, list) or len(time) != 2 or any(type(v) is not int or not 0 <= v <= 0xffffffff for v in time) or time[1] == 0:
            issue(row, 'invalid_time_outputs'); continue
        clock = e.get('clock', {})
        # Export scalar timing only, never the captured guest memory or addresses.
        fields = ('ee_ticks', 'accepted_frames', 'dropped_frames', 'played_frames',
                  'silence_frames', 'dry_events', 'source_position_frames')
        valid_clock = clock.get('timeline_valid') and clock.get('pipe_valid') and all(
            type(clock.get(k)) is int and 0 <= clock[k] <= 0xffffffffffffffff for k in fields)
        current_clock = {k: clock[k] for k in fields} if valid_clock else None
        adma = clock.get('adma')
        if current_clock is not None and isinstance(adma, dict):
            scalar = ('epoch', 'iop_cycles', 'output_frames', 'sink_frames')
            arrays = ('accepted', 'consumed', 'queued', 'padding', 'discarded')
            valid_adma = adma.get('valid') and all(type(adma.get(k)) is int and 0 <= adma[k] <= 0xffffffffffffffff for k in scalar)
            valid_adma = valid_adma and all(isinstance(adma.get(k), list) and len(adma[k]) == 2 and
                all(type(v) is int and 0 <= v <= 0xffffffffffffffff for v in adma[k]) for k in arrays)
            if valid_adma:
                current_clock['adma'] = {k: adma[k] for k in scalar+arrays}
                if any(adma['accepted'][c]+adma['padding'][c]-adma['consumed'][c]-adma['discarded'][c] != adma['queued'][c] for c in range(2)):
                    issue(row, 'adma_queue_accounting_mismatch')
            else: issue(row, 'adma_clock_unavailable_or_invalidated')
        if not valid_clock: issue(row, 'missing_host_clock')
        last = row['last_time']
        if last and time[0]*last[1] < last[0]*time[1]:
            issue(row, 'original_time_rewind_requires_loop_or_reset_evidence')
        old_clock = row['last_clock']
        if old_clock and current_clock:
            if 'adma' in old_clock and 'adma' in current_clock:
                a,b=old_clock['adma'],current_clock['adma']
                if a['epoch'] != b['epoch']: issue(row, 'adma_epoch_changed')
                elif any(b[k] < a[k] for k in ('iop_cycles','output_frames','sink_frames')) or any(
                    b[k][c] < a[k][c] for k in ('accepted','consumed','padding','discarded') for c in range(2)):
                    issue(row, 'adma_clock_discontinuity')
            if any(current_clock[k] < old_clock[k] for k in fields): issue(row, 'host_clock_discontinuity')
            if any(current_clock[k] > old_clock[k] for k in ('dropped_frames', 'silence_frames', 'dry_events')):
                issue(row, 'host_drop_or_underrun')
        if row['first_time'] is None:
            row['first_time'] = time; row['first_clock'] = current_clock
        row['last_time'] = time; row['last_clock'] = current_clock; row['time_polls'] += 1
        if current_clock is not None and 'adma' in current_clock:
            row['time_witnesses'].append((ordinal, time, current_clock['adma']['sink_frames']))
    if not include_cue_witnesses:
        for row in rows:
            for key in ('time_witnesses', 'stop_ordinal', 'stop_return_ordinal'):
                del row[key]
    return rows

def summarize(trace, include_cue_witnesses=False):
    if trace.get('format') != 'at1-adxt-passive-v1':
        raise ValueError('unsupported capture format')
    if trace.get('elf_sha256') != ELF_SHA256:
        raise ValueError('unexpected boot ELF identity')
    events = trace['events']
    if len(events) > 2048 or len(events) != trace['retained']:
        raise ValueError('invalid bounded capture')
    counts = {name: sum(e['pc'] == pc for e in events) for name, pc in (CONTROL | POLL).items()}
    clocks = [e['clock'] for e in events if e.get('clock', {}).get('timeline_valid')]
    pipe = [c for c in clocks if c.get('pipe_valid')]
    return {'format': 'at1-audio-evidence-summary-v1', 'observed': trace['observed'],
            'retained': len(events), 'loss': trace['loss'], 'hook_counts': counts,
            'missing_hooks': [name for name, count in counts.items() if not count],
            'timeline_snapshots': len(clocks), 'pipe_snapshots': len(pipe),
            'first_clock': clocks[0] if clocks else None,
            'last_clock': clocks[-1] if clocks else None,
            'source_position_semantics': 'SoundPipe nominal input position, not DAC clock; flush/WSOLA can jump',
            'track_timelines': track_timelines(events, trace['loss'], include_cue_witnesses),
            'original_time_semantics': 'Game time includes queue estimates and optional guest-tick smoothing; not a per-track DAC clock',
            'playback_synchronized': False, 'replacement_allowed': False,
            'readiness': 'Evidence only; hook presence alone does not prove native playback ownership or complete coverage'}

def qualify_cue(report, archive, member):
    """Check an isolated observed lifecycle, never authorize a takeover."""
    issues = []
    loss = report['loss']
    # Intentional coalescing/stride sampling is compatible with positive
    # observations. Capacity loss is not: it can hide a competing lifecycle.
    for reason in ('control_capacity_dropped', 'poll_capacity_dropped', 'poll_evicted'):
        count = loss.get(reason)
        if type(count) is not int or count < 0:
            issues.append(f'missing_or_invalid_{reason}')
        elif count:
            issues.append(reason)
    rows = report['track_timelines']
    matches = [r for r in rows if (r['archive'], r['member']) == (archive, member)]
    if len(matches) != 1:
        issues.append('expected_exactly_one_observed_requested_cue')
    else:
        row = matches[0]
        issues.extend(i for i in row['issues'] if i not in issues)
        if row['stop_return_ordinal'] is None:
            issues.append('missing_stop_return')
        # Look at starts/stops, not just overlapping GetTime clocks. The
        # runtime counters are shared by other cues and never attribute PCM.
        for other in rows:
            if other is row:
                continue
            if ((row['stop_return_ordinal'] is None or other['start_ordinal'] < row['stop_return_ordinal'])
                    and (other['stop_return_ordinal'] is None or other['stop_return_ordinal'] > row['start_ordinal'])):
                issues.append('overlapping_observed_cue')
                break
        pause = [e for e in row['controls'] if e['kind'] == 'pause']
        if [e['value_u32'] for e in pause] != [1, 0]:
            issues.append('expected_one_pause_then_resume')
        else:
            pause_at, resume_at = (e['ordinal'] for e in pause)
            before = [w for w in row['time_witnesses'] if w[0] < pause_at]
            after = [w for w in row['time_witnesses'] if w[0] > resume_at]
            if not before:
                issues.append('missing_pre_pause_time_and_adma')
            if len(after) < 2:
                issues.append('missing_post_resume_time_and_adma')
            else:
                (_, (a, a_rate), a_sink), (_, (b, b_rate), b_sink) = after[0], after[-1]
                if b * a_rate <= a * b_rate or b_sink <= a_sink:
                    issues.append('no_post_resume_clock_progress')
    return {'archive': archive, 'member': member, 'observed_lifecycle_complete': not issues,
            'issues': issues, 'playback_synchronized': False, 'replacement_allowed': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--qualify-cue', nargs=2, type=lambda v: int(v, 0),
                        metavar=('ARCHIVE', 'MEMBER'),
                        help='require one observed start→pause→resume→stop lifecycle')
    args = parser.parse_args()
    if args.qualify_cue is not None and not all(0 <= v <= 0xffffffff for v in args.qualify_cue):
        parser.error('ARCHIVE and MEMBER must fit unsigned 32-bit integers')
    with args.trace.open('rb') as f:
        raw = f.read(LIMIT+1)
    if len(raw)>LIMIT:raise ValueError('capture exceeds 9 MiB bound')
    report = summarize(json.loads(raw), include_cue_witnesses=args.qualify_cue is not None)
    if args.qualify_cue is not None:
        report['cue_qualification'] = qualify_cue(report, *args.qualify_cue)
    print(json.dumps(report, indent=2))
    return int(args.qualify_cue is not None and not report['cue_qualification']['observed_lifecycle_complete'])


if __name__=='__main__':
    raise SystemExit(main())
