#!/usr/bin/env python3
"""Stage the verified Viola Forest game save for an operator-owned Nemo QA run.

Run inside agent-storage; launch the player separately while that run is active.
This does not start the game, send input, or modify the archived save.
"""
import argparse
import hashlib
import os
from pathlib import Path
import zipfile

from probe_portable import read_qa_card

WORKSPACE = Path(__file__).resolve().parents[3]
ARCHIVE = (WORKSPACE / 'logs/agent-runs/at-v14-save-slot01-9caa9bd3d3e14bf898dbcbf184e2ed22'
           / 'kept/out/card-evidence.zip')
CARD_SHA256 = '7c39b9ee880572b71e46bd848b019101a910aaa427f0b5d95a4e60ff6e93e30e'
PACK_SHA256 = '9228a1c25d1b9adcf929d88595ecbedb386e7f5ffb2a7a5f4d1c0985e6d166b7'
PACK = Path(__file__).resolve().parents[1] / 'localization/ru-opening/opening.at1ru'


def stage(owned_run: Path, archive: Path, pack: Path) -> Path:
    if hashlib.sha256(pack.read_bytes()).hexdigest() != PACK_SHA256:
        raise ValueError('Nemo QA requires the pinned opening.at1ru')
    card = read_qa_card(archive)
    if hashlib.sha256(card).hexdigest() != CARD_SHA256:
        raise ValueError('expected the actual archived Viola Forest slot 01 save')
    data = owned_run / 'nemo-user-data'
    data.mkdir()  # fail on any existing destination, even an empty one
    with (data / 'card.ps2').open('xb') as out:
        out.write(card)
    return data


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, default=ARCHIVE,
                        help='same immutable QA evidence ZIP if relocated')
    args = parser.parse_args()
    if not os.environ.get('AGENT_RUN_DIR'):
        parser.error('run inside agent-storage')
    try:
        print(stage(Path(os.environ['AGENT_RUN_DIR']).resolve(strict=True), args.archive, PACK))
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
