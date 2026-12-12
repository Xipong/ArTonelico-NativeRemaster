"""Real encounter admission uses native publications, with no installed atlas."""
import os
from pathlib import Path

import pytest
from ui_component import NO_LEAKS, hud, run_native

encounter_binary = hud('native_encounter_publication', 'upstream/runtime/runtime/src/at1_encounter_gauge.cpp').fixture()


def test_encounter_finish_viewport_revocation(encounter_binary):
    run_native(encounter_binary, '--finish', environment=NO_LEAKS,
               expect=('encounter finish: live, focus revocation, resize, recovery and strict refusals',))


def test_encounter_publication_admission(request):
    elf = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not elf or not Path(elf).is_file():
        pytest.skip('requires the pinned retail AT1_ELF for the real cold-boot binding')
    run_native(request.getfixturevalue('encounter_binary'), elf, environment=NO_LEAKS, timeout=90,
               expect=('33 real encounter admission cases;',))
