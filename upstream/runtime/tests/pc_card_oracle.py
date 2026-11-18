#!/usr/bin/env python3
"""Differential and SIO2 filesystem test: python tests/pc_card_oracle.py PATH/TO/ps2savetest."""
import runpy
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def main(exe):
    oracle = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'scripts' / 'mcformat.py'))
    epoch = time.strptime('2000-01-01 00:00:00', '%Y-%m-%d %H:%M:%S')
    with tempfile.TemporaryDirectory(prefix='pc card oracle ') as work:
        card = Path(work) / 'card.ps2'

        def run(mode):
            subprocess.run([str(exe), f'pc-card-{mode}', str(card)], check=True, timeout=30)

        run('init')
        if card.read_bytes() != oracle['make_card'](epoch):
            raise SystemExit('compiled initial card differs from the source-proven oracle')
        if oracle['check_card'](str(card)):
            raise SystemExit('oracle rejected the compiled empty filesystem')
        run('save')
        run('read')
        if oracle['check_card'](str(card)):
            raise SystemExit('oracle rejected the filesystem after guest SIO2 writes')
    print('PC card oracle: byte-identical empty image and valid filesystem after SIO2 save/relaunch')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    main(Path(sys.argv[1]).resolve(strict=True))
