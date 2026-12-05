from pathlib import Path
import re

owners = Path('config/code-owners.json')
source = owners.read_text()
pattern = r'^<<<<<<< HEAD\n([^\n]+)\n=======\n[^\n]+\n>>>>>>> 519bee41[^\n]+\n'
source, matches = re.subn(pattern, lambda match: match[1].replace(
    '{"path": "upstream/runtime/host/simulation_clock.hpp"}',
    '{"path": "upstream/runtime/runtime/include/ps2/at1_hitch_history.hpp", "symbols": ["History"]}, '
    '{"path": "upstream/runtime/host/simulation_clock.hpp"}') + '\n', source, flags=re.MULTILINE)
assert matches == 1 and '<<<<<<<' not in source
owners.write_text(source)

launcher = Path('tools/windows_private_launch.ps1')
source = launcher.read_text()
pattern = r'^<<<<<<< HEAD\n((?:[^\n]+\n){2})=======\n(?:[^\n]+\n){2}>>>>>>> 519bee41[^\n]+\n'
source, matches = re.subn(pattern, lambda match: match[1].replace(
    '"AT1_NATIVE_IO_TRACE"', '"AT1_HITCH_HISTORY_MS","AT1_NATIVE_IO_TRACE"').replace(
    '"AT1_HAL_PIPELINE_CACHE"', '"AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA"'),
    source, flags=re.MULTILINE)
assert matches == 1 and '<<<<<<<' not in source
launcher.write_text(source)
