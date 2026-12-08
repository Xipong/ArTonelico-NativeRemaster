"""Execute all retail admission alternatives for the Hotaru lost-Shurelia scene."""
import os
from pathlib import Path

import pytest
from story_admission_source import run_fixture, source
from instrument_resource_units import instrument_hotaru_admission


@pytest.mark.parametrize('candidate', [False, True], ids=['retail', 'fixed'])
def test_hotaru_scene_waits_for_misha(raw_aot, tmp_path, candidate):
    unit = (raw_aot / 'unit_0025.cpp').read_text()
    cpp = source(raw_aot, instrument_hotaru_admission(unit) if candidate else None)
    cpp += 'constexpr bool fixed = ' + ('true' if candidate else 'false') + ';\n'
    cpp += r"""
int main(int argc, char** argv) {
    check(argc == 2, "ELF argument");
    load_story_elf(argv[1]);
    const auto flag = [](unsigned event, bool done) { st8(0xd05fc8 + 8*event, done); };
    const auto party = [](std::initializer_list<unsigned> members) {
        unsigned count = 0;
        for (const auto member : members) st16(0xd04390 + 2*count++, member);
        st16(0xd043b0, count);
    };
    flag(411, true);
    for (unsigned branch = 0; branch < 5; ++branch) {
        const unsigned entry[] = {1, 4, 1, 4, 2};
        st8(0xd03bda, branch < 2);
        flag(886, branch >= 2);
        party({0, 1, 7});
        st16(0xa7a7cc, 0xffff);
        for (int attempt = 0; attempt < 2; ++attempt) {
            check(admit(889, 20, entry[branch]) == !fixed, "Misha absent after the party split");
            check(ld16(0xa7a7cc) == (fixed ? 0xffff : branch), "absent-party branch selection");
            check(!ld8(0xd05fc8 + 8*889), "pending episode must remain unconsumed");
        }
        party({7, 0, 1, 2});
        check(admit(889, 20, entry[branch]) && ld16(0xa7a7cc) == branch, "authored route after reunion");
        flag(889, true);
        check(!admit(889, 20, entry[branch]), "episode remains once-only");
        flag(889, false);
        party({0, 1, 2});
        check(!admit(889, 20, entry[branch]), "Shurelia still required");
        party({0, 1, 2, 7});
        check(!admit(889, 20, 3) && !admit(889, 19, entry[branch]), "wrong location or trigger");
    }
    flag(411, false);
    check(!admit(889, 20, 1), "story prerequisite");
}
"""
    run_fixture(tmp_path, cpp, Path(os.environ['AT1_ELF']))
