"""Document the SDL→QPC join and its timing resolution."""

from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'docs/input/core/native-input-events.md'
source = path.read_text(encoding='utf-8')
old = '''The host `input-sdl-key` frame is the last renderer marker. Match one key
and action by direction, edge, order and the bounded timestamps. Discard
ambiguous matches.'''
new = '''The host `input-sdl-key` frame is the last renderer marker. Use the midpoint
of its monotonic bracket and subtract the unsigned 32-bit difference between
the nearby SDL tick and the event timestamp in milliseconds. Report timer
resolution and bracket width with this estimate of the SDL queue time. Match
one key and action by direction, edge, order and the bounded timestamps.
Discard ambiguous matches.'''
if source.count(old) != 1:
    raise ValueError('Expected one SDL timing contract anchor')
path.write_text(source.replace(old, new), encoding='utf-8')
