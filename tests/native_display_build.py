"""Select the production display owners for white-box native GPU fixtures."""
from pathlib import Path
import re

TESTS = Path(__file__).resolve().parent
QUOTED_INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)


def display_sources(fixture, gpu):
    """Follow fixture includes; ordinary GPU-boundary stubs need no backend."""
    pending = [Path(fixture).resolve()]
    visited = set()
    while pending:
        source = pending.pop()
        if source in visited:
            continue
        visited.add(source)
        for include in QUOTED_INCLUDE.findall(source.read_text()):
            if include == 'native_display_fixture.hpp' or include.startswith('render/gpu/display/'):
                return sorted((gpu / 'display').glob('*.cpp'))
            for candidate in (source.parent / include, TESTS / include):
                if candidate.is_file():
                    pending.append(candidate.resolve())
                    break
    return []
