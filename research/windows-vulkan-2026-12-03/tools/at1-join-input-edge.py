"""Join process-local SDL key ingress, pad delivery, and one verified display source."""

import argparse
from decimal import Decimal
import json
from pathlib import Path
from runpy import run_path


TRIALS = run_path(str(Path(__file__).with_name('at1-compare-trials.py')))
SCANCODE_M = 16
ACTION_R2 = 19
PAD_R2 = 0x0200


def only(rows, name):
    if len(rows) != 1:
        raise ValueError(f'Expected one {name} record, observed {len(rows)}')
    return rows[0]


def analyze(root, effect_source):
    run, native = TRIALS['read_native'](root)
    phases = {}
    for line in native:
        if match := TRIALS['TAIL'].fullmatch(line):
            kind, frame, a, b, first, last = match.groups()
            phases.setdefault(kind, []).append(tuple(map(int, (frame, a, b, first, last))))
    enqueued = only([row for row in phases.get('input-qa-enqueue', []) if row[2] == 3], 'accepted M enqueue')
    event = only([row for row in phases.get('input-sdl-key', [])
                  if row[2] & 0xFFFF == SCANCODE_M and row[2] & 0x10000], 'SDL M press')
    latched = only([row for row in phases.get('input-ee-latch', [])
                    if (row[2] >> 16) & 0x7FFF == ACTION_R2 and row[2] & 0x80000000], 'EE R2 latch')
    sent = only([row for row in phases.get('input-sio2-response', [])
                 if row[3] >= latched[3] and row[2] & PAD_R2], 'SIO2 R2 response')
    event_tick = event[1]
    if latched[2] >> 32 != event_tick:
        raise ValueError('SDL and the matched EE latch carry different event ticks')
    delta_ms = ((event[2] >> 32) - event_tick) & 0xFFFFFFFF
    estimate = (event[3]+event[4]) // 2 - delta_ms * 1_000_000
    to_ms = TRIALS['milliseconds']
    result = {'player_sha256': run['runner_sha256'], 'enqueue_marker': enqueued[0],
              'sdl_marker': event[0], 'ee_latch_frame': latched[0], 'ee_event_sequence': latched[1],
              'sio2_frame': sent[0], 'sdl_clock_resolution_ms': 1,
              'sdl_clock_correlation_bracket_ms': to_ms(event[4]-event[3]),
              'enqueue_to_latch_ms': to_ms(latched[3]-enqueued[3]),
              'sdl_to_latch_estimate_ms': to_ms(latched[3]-estimate),
              'sdl_to_sio2_estimate_ms': to_ms(sent[3]-estimate)}
    if polls := phases.get('input-sio2-poll'):
        result['polls_near_enqueue'] = [
            {'frame': frame, 'observed_pad_mask': mask, 'full_pad_mask': full_state,
             'enqueue_to_poll_ms': to_ms(when-enqueued[3])}
            for frame, mask, full_state, when, _ in polls
            if enqueued[0]-1 <= frame <= latched[0]+1
        ]
        result['neutral_polls_before_latch'] = sum(
            frame == enqueued[0] and mask == 0 and enqueued[3] < when < latched[3]
            for frame, mask, _, when, _ in polls
        )
    if effect_source is not None:
        if effect_source <= latched[0]:
            raise ValueError('Effect source was rendered before EE latched this input')
        display, loss, tail = TRIALS['read_display'](root, run['private_launch'], False)
        present = only([row for row in phases.get('present', []) if row[0] == effect_source], 'effect-source Present')
        match = only([time for time, entry in display.items()
                      if present[3] <= time * 100 <= present[4] and entry['Dropped'] == '0'
                      and entry['msUntilDisplayed'] and Decimal(entry['msUntilDisplayed']) > 0], 'displayed effect source')
        if tail or not any(time > match for time in loss):
            raise ValueError('ETW capture did not qualify the effect source')
        shown = Decimal(match * 100) + Decimal(display[match]['msUntilDisplayed']) * 1_000_000
        result['effect_source'] = effect_source
        result['display_mode'] = display[match]['PresentMode']
        result['sdl_to_display_estimate_ms'] = to_ms(shown-estimate)
        result['enqueue_to_display_ms'] = to_ms(shown-enqueued[3])
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--effect-source', type=int, help='first changed source confirmed independently')
    args = parser.parse_args()
    print(json.dumps(analyze(args.capture, args.effect_source), indent=2))
