"""Independent hashlib oracle for the shared native identity digest."""
from pathlib import Path
import hashlib
import os
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_shared_sha256_padding_and_asset_bytes(tmp_path):
    core = Path(os.environ.get('PS2_RUNTIME_ROOT', ROOT / 'upstream/runtime/core'))
    compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('c++')
    if not compiler:
        pytest.skip('C++20 compiler unavailable')
    source = tmp_path / 'hash.cpp'
    source.write_text(r'''
#include "at1_sha256.hpp"
#include <cstdio>
#include <iterator>
#include <iostream>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
int main() {
#ifdef _WIN32
    // A binary asset may contain 0x1A. Text mode treats it as end-of-file.
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 2;
#endif
    const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{std::cin}, {});
    const auto hash = at1::identity::sha256(bytes);
    for (const unsigned chunk : {1u, 55u, 64u, 65u, 4096u}) {
        at1::identity::Sha256 stream;
        std::span<const std::uint8_t> rest(bytes);
        while (!rest.empty()) {
            const auto count=std::min<std::size_t>(rest.size(),chunk);
            stream.update(rest.first(count));
            rest=rest.subspan(count);
        }
        if (hash!=stream.finish()) return 1;
    }
    for (const auto byte: hash) std::printf("%02x", static_cast<unsigned>(byte));
}
''')
    binary = tmp_path / 'sha'
    subprocess.run([*shlex.split(compiler), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I', str(core / 'runtime/include'), str(source), '-o', str(binary)], check=True)
    for n in (0, 1, 55, 56, 63, 64, 65, 127, 128, 129, 256, 100001):
        data = bytes((i * 37 + (i >> 8)) & 255 for i in range(n))
        assert subprocess.check_output([binary], input=data).decode() == hashlib.sha256(data).hexdigest()
