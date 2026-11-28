"""Independent hashlib oracle for the shared native identity digest."""
from pathlib import Path
import hashlib
import os
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_shared_sha256_padding_and_asset_bytes(tmp_path):
    native = ROOT / 'native'
    mirror = ROOT / 'upstream/runtime/runtime/include'
    assert (native / 'at1_sha256.hpp').read_bytes() == (mirror / 'at1_sha256.hpp').read_bytes()
    assert (native / 'at1_model_sha256.hpp').is_file()
    assert not (mirror / 'at1_model_sha256.hpp').exists()

    compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('c++')
    if not compiler:
        pytest.skip('C++20 compiler unavailable')
    source = tmp_path / 'hash.cpp'
    source.write_text(r'''
#include "at1_sha256.hpp"
#include "at1_model_sha256.hpp"
#include <cstdio>
#include <iterator>
#include <iostream>
#include <vector>
int main() {
    const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{std::cin}, {});
    const auto hash = at1::identity::sha256(bytes);
    if (hash != at1::model_resource::detail::sha256(bytes)) return 1;
    for (const auto byte: hash) std::printf("%02x", static_cast<unsigned>(byte));
}
''')
    binary = tmp_path / 'sha'
    subprocess.run([*shlex.split(compiler), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I', str(native), str(source), '-o', str(binary)], check=True)
    for n in (0, 1, 55, 56, 63, 64, 65, 127, 128, 129, 256, 100001):
        data = bytes((i * 37 + (i >> 8)) & 255 for i in range(n))
        assert subprocess.check_output([binary], input=data).decode() == hashlib.sha256(data).hexdigest()
