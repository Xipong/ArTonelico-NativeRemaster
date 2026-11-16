#!/usr/bin/env python3
"""Local bounded ADXT evidence summary; never uploads or prints raw memory/PCM."""
import argparse
import json
from pathlib import Path

LIMIT = 9 * 1024 * 1024
CONTROL = {'start': 0x3AA378, 'stop': 0x3A7968, 'pause': 0x3A96B0,
           'volume': 0x3A8770, 'loop_flag': 0x3A9428}
POLL = {'status': 0x3A7A74, 'time': 0x3A7E0C, 'sample_count': 0x3A81C4,
        'completed': 0x3A913C, 'loop_count': 0x3A93DC}

def summarize(trace):
    if trace.get('format') != 'at1-adxt-passive-v1':
        raise ValueError('unsupported capture format')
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
            'readiness': 'Evidence only; hook presence alone does not prove native playback ownership or complete coverage'}

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('trace',type=Path)
    args=parser.parse_args()
    with args.trace.open('rb') as f:
        raw=f.read(LIMIT+1)
    if len(raw)>LIMIT:raise ValueError('capture exceeds 9 MiB bound')
    print(json.dumps(summarize(json.loads(raw)),indent=2))

if __name__=='__main__':main()
