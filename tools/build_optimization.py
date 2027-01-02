"""AT workspace and receipt policy for the shared player optimization inputs."""
from pathlib import Path
import runpy

from native_sources import RUNTIME_PREFIX, source_file


FORMAT = 'at1-build-optimization-v1'
# Execute the canonical source without reading or writing bytecode in core/.
_engine = runpy.run_path(str(source_file(Path(__file__).resolve().parents[1],
                                        RUNTIME_PREFIX + 'core/tools/tkte_optimization.py')))
add_arguments = _engine['add_arguments']


class Optimization(_engine['Optimization']):

    def identity(self) -> dict:
        result = {'format': FORMAT, 'lto': self.lto, 'pgo': 'off'}
        if self.generate is not None:
            result.update(pgo='generate', output=str(self.generate), counter_update='atomic')
        elif self.profile is not None:
            result.update(pgo='use', profile_sha256=self.profile_sha256)
        return result

    def receipt(self) -> dict:
        result = {'identity': self.identity()}
        if self.profile is not None:
            result['profile_input'] = str(self.profile)
        return result

    def cache_identity(self) -> dict:
        # Preserve the existing ordinary-build workspace. Its command flags are
        # unchanged; opt-in configurations get distinct retained object graphs.
        return {} if self.identity() == Optimization().identity() else {'optimization': self.identity()}
