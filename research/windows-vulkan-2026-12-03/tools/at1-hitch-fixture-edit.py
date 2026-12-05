from pathlib import Path

fixture = Path('tests/rendering/presentation/native_host_pacing_cpu.cpp')
source = fixture.read_text()
include = '#include "simulation_clock.hpp"\n'
assert source.count(include) == 1
fixture.write_text(source.replace(include, include + '#include "ps2/at1_hitch_history.hpp"\n'))

test = Path('tests/rendering/presentation/test_simulation_clock.py')
source = test.read_text()
invocation = "                    '-I' + str(HOST), str(source), '-o', str(binary)], check=True)"
assert source.count(invocation) == 1
test.write_text(source.replace(invocation, "                    '-I' + str(HOST), '-I' + str(HOST.parent / 'runtime/include'),\n"
                                          "                    str(source), '-o', str(binary)], check=True)"))
