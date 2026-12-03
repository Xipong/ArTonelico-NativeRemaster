#!/usr/bin/env python3
"""Summarize bounded game audio commands and shared CRI clocks without raw RAM."""
import argparse
from collections import Counter
import json
from pathlib import Path

ELF_SHA256 = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"
LIMIT = 4 * 1024 * 1024
HOOK_NAMES = {
    0x1482D0: 'game_play', 0x148348: 'game_control', 0x148628: 'game_volume',
    0x3A7968: 'stop', 0x3A96B0: 'pause', 0x3A8770: 'volume', 0x3A9428: 'loop_flag',
    0x3A7A74: 'status', 0x3A7E0C: 'time', 0x3A81C4: 'sample_count',
    0x3A913C: 'completed', 0x3A93DC: 'loop_count',
}


def summarize(trace):
    if trace.get('format') != 'at1-cri-passive-v2':
        raise ValueError('unsupported capture format')
    if trace.get('elf_sha256') != ELF_SHA256:
        raise ValueError('unexpected boot ELF identity')
    events = trace['events']
    if len(events) > 2048 or len(events) != trace['retained']:
        raise ValueError('invalid bounded capture')
    ordinals = [event['ordinal'] for event in events]
    if (any(type(n) is not int or not 0 <= n < trace['observed'] for n in ordinals)
            or any(a >= b for a, b in zip(ordinals, ordinals[1:]))):
        raise ValueError('invalid event order')
    pcs = Counter(event['pc'] for event in events)
    counts = {name: pcs[pc] for pc, name in HOOK_NAMES.items()}
    clocks = [event['clock'] for event in events if event.get('clock', {}).get('timeline_valid')]
    return {'format': 'at1-cri-passive-summary-v2', 'observed': trace['observed'],
            'retained': len(events), 'loss': trace['loss'], 'hook_counts': counts,
            'missing_hooks': [name for name, count in counts.items() if not count],
            'timeline_snapshots': len(clocks),
            'pipe_snapshots': sum(bool(clock.get('pipe_valid')) for clock in clocks),
            'first_clock': clocks[0] if clocks else None,
            'last_clock': clocks[-1] if clocks else None,
            'source_position_semantics': 'Nominal SoundPipe input frame position before device playback'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    args = parser.parse_args()
    with args.trace.open('rb') as file:
        raw = file.read(LIMIT + 1)
    if len(raw) > LIMIT:
        raise ValueError('capture exceeds 4 MiB bound')
    print(json.dumps(summarize(json.loads(raw)), indent=2))


if __name__ == '__main__':
    main()
