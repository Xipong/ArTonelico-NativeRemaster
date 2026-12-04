#!/usr/bin/env python3
"""Stage the verified Viola Forest game save for an operator-owned Nemo QA run.

Set AGENT_RUN_DIR to a fresh work directory; launch the player separately.
This does not start the game, send input, or modify the archived save.
"""
import argparse
import hashlib
import os
from pathlib import Path
import zipfile

from probe_portable import read_qa_card

CARD_SHA256 = '7c39b9ee880572b71e46bd848b019101a910aaa427f0b5d95a4e60ff6e93e30e'
PACK_SHA256 = '7a79bf62c92ad0671e7d0be70da471f2635e815420635f55d8c00a49b0c32c0a'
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
    parser.add_argument('--archive', type=Path, required=True,
                        help='immutable QA evidence ZIP (verified against the pinned card hash)')
    args = parser.parse_args()
    if not os.environ.get('AGENT_RUN_DIR'):
        parser.error('set AGENT_RUN_DIR to a fresh work directory')
    try:
        print(stage(Path(os.environ['AGENT_RUN_DIR']).resolve(strict=True), args.archive, PACK))
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
