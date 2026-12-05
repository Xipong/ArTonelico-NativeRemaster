from pathlib import Path
import sys


fixture = Path(sys.argv[1]) / 'tests/render_barriers_cpu.cpp'
source = fixture.read_text(encoding='utf-8')
anchor = '#include "queue.hpp"\n'
if source.count(anchor) != 1:
    raise ValueError(f'Cannot add hitch history to {fixture}')
fixture.write_text(source.replace(anchor, anchor + '#include "ps2/at1_hitch_history.hpp"\n'),
                   encoding='utf-8', newline='\n')
