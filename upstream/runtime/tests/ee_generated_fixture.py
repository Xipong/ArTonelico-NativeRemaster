"""Run TurboKurwaTwinEngine translator checks with this adapter's runtime headers."""
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get("PS2_RUNTIME_ROOT", ROOT / "core")).resolve()
sys.path.insert(0, str(CORE / "tests"))
from ee_program import BASE, Fixture, elf, translate

_fixture = Fixture(ROOT, CORE)
execute = _fixture.execute
compile_program = _fixture.compile_program

if __name__ == "__main__":
    _fixture.main()
