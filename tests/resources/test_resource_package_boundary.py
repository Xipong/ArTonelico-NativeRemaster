"""Resource values remain usable after copy, move, input changes and reload."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_header_delivery import source_export, include_flags
from test_native_resource_manifest import package_fixture


def test_package_values_survive_copy_move_and_input_lifetime(tmp_path):
    blob, receipt, *_ = package_fixture(tmp_path / 'assets', 2)
    (tmp_path / 'package.bin').write_bytes(blob)
    fields = [*(json.dumps(receipt[k]) for k in ('elf_sha256', 'blob_sha256', 'pack_sha256')),
              *(str(receipt[k]) + 'u' for k in ('blob_bytes', 'asset_count', 'root_ordinal',
                                               'root_sector', 'root_size', 'inner_elf_offset')),
              json.dumps(receipt['root_name'])]
    driver = r'''
#include "at1_resource_package.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <utility>
using namespace ps2::at1_native_resources;
int main(int argc, char **argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    assert(input);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
    const PackageBinding binding = BINDING;
    std::string error;
    Package original;
    assert(!original.ready() && original.payload(0).empty());
    assert(original.load(bytes, error, binding) && error.empty());
    const auto payload = original.payload(0);
    const std::vector<std::uint8_t> expected(payload.begin(), payload.end());
    const auto published = original.source_catalog();
    assert(published && published->assets.size() == 2);
    Package copied = original;
    Package moved = std::move(original);
    bytes.assign(bytes.size(), 0);
    // None of these results depends on the layout, allocator or class size.
    for (const auto *package : {&copied, &moved}) {
        assert(package->ready());
        const auto actual = package->payload(0);
        assert(std::vector<std::uint8_t>(actual.begin(), actual.end()) == expected);
        assert(package->find("res/TIM/test/asset-000.tm2"));
        assert(!package->find("missing") && package->payload(999).empty());
    }
    assert(!moved.load(bytes, error, binding));
    assert(!moved.ready() && !error.empty());
    assert(copied.ready() && published->assets[0].tim2 == expected);
    const auto remaining = copied.payload(0);
    assert(std::vector<std::uint8_t>(remaining.begin(), remaining.end()) == expected);
}
'''.replace('BINDING', '{' + ','.join(fields) + '}')
    cpp = tmp_path / 'consumer.cpp'
    cpp.write_text(driver)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler or not shutil.which(compiler[0]):
        pytest.skip('C++20 compiler unavailable')
    delivered = source_export()
    binary = tmp_path / 'consumer'
    build = subprocess.run([*compiler, '-std=c++20', '-O1', *include_flags(delivered),
                            str(cpp), str(delivered / 'native/at1_resource_package.cpp'),
                            '-o', str(binary)], capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    result = subprocess.run([str(binary), str(tmp_path / 'package.bin')],
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
