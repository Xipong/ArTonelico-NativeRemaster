"""Read the same installed soundtrack used by PLAYER, in retail cue order."""
from functools import lru_cache
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from install_stream_audio import COMPONENT_PATH, validate


@lru_cache(maxsize=1)
def retail_tracks(game_data):
    directory = Path(game_data) / COMPONENT_PATH
    receipt = validate(directory)
    return tuple(directory / row['path'] for row in receipt['files'] if 'member' in row)
