"""A profiler requested at or before the loaded guest frame must start once."""
from native_fixture_build import NativeProgram, run_native


def test_profile_start_on_loaded_timeline(tmp_path):
    source = tmp_path / 'profile_start.cpp'
    source.write_text(r'''
#include "profile.hpp"
#include <cassert>
namespace ps2 {
Options g_options;
std::uint64_t frame;
std::uint64_t frame_count() { return frame; }
}
unsigned arms, callbacks;
void arm() { ++arms; }
int main() {
    for (unsigned target : {0u,99u,100u,101u,103u}) {
        arms=callbacks=0;
        ps2::frame=100;
        ps2::g_options.on_vblank=[] { ++callbacks; };
        arm_profile_from(target,arm);
        assert(arms==(target<=100));
        for (auto frame : {101u,104u,90u,103u,104u}) {
            ps2::frame=frame;ps2::g_options.on_vblank();
        }
        assert(arms==1 && callbacks==5);
    }
}
''')
    program = NativeProgram((source,), ('upstream/runtime/host','upstream/runtime/runtime/include','native'), ('-O2',))
    run_native(program.build(tmp_path / 'profile-start'))
