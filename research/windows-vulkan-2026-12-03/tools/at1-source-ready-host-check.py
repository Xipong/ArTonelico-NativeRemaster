"""Run the two source clock fixtures with an isolated temp directory."""

from pathlib import Path
from runpy import run_path
import sys
from tempfile import TemporaryDirectory


checkout = Path(sys.argv[1])
sys.path.insert(0, str(checkout / 'tests'))
cases = run_path(str(checkout / 'tests/rendering/presentation/test_simulation_clock.py'))
with TemporaryDirectory(prefix='at1-ready-cadence-') as name:
    scratch = Path(name)
    cases['test_simulation_clock'](scratch)
    cases['test_host_pacing_posts_sources_and_preserves_game_cadence'](scratch)
