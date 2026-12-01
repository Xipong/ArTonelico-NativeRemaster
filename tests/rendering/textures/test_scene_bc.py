"""Exercise the live PC scene descriptor validator with exact payload bounds."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from cpp_source import scope

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime'
GPU = RUNTIME / 'runtime/src/render/gpu'


class Bounds(unittest.TestCase):
    def test_payload(self):
        source = scope((GPU / 'hwdraw.cpp').read_text(), 'bool scene_replacement_payload(')
        code = '#include "hwdraw.hpp"\n#include <cassert>\nusing namespace ps2::renderer::gpu::hw;\n' + source
        code += r'''
int main() {
    unsigned h[7] = {5,7,0,0,5,7,1};
    for (unsigned format = 1; format <= 5; ++format) for (unsigned flag : {0u, 256u}) {
        h[6] = format | flag;
        const unsigned words = format >= 4 ? 35 : format == 1 ? 8 : 16;
        assert(scene_replacement_payload(h, words));
        assert(!scene_replacement_payload(h, words - 1));
    }
    h[6] = 4 | 512;  // Only nearest is an authored override of DDS sampling.
    assert(!scene_replacement_payload(h, 1000));
    h[6] = 6;
    assert(!scene_replacement_payload(h, 1000));
    h[6] = 4;
    h[0] = 0;
    assert(!scene_replacement_payload(h, 1000));
    h[0] = 8193;
    assert(!scene_replacement_payload(h, ~0u));
    h[0] = 5;
    h[4] = 2;
    assert(!scene_replacement_payload(h, 1000));
    h[4] = 5;
    h[2] = 2048;
    assert(!scene_replacement_payload(h, 1000));
    assert(!scene_replacement_payload(std::span(h, 6), 1000));
}
'''
        includes = (GPU, RUNTIME / 'runtime/include', RUNTIME / 'engine/include',
                    ROOT / 'native', ROOT / 'native/hal/include')
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            cpp, binary = path / 'scene-bc.cpp', path / 'scene-bc'
            cpp.write_text(code)
            subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                            *['-I' + str(include) for include in includes],
                            str(cpp), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))


if __name__ == '__main__':
    unittest.main()
