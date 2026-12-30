"""Authenticated pipe TIM2 bytes through the pre-GIF engine material decoder."""
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tests'))
from install_rpk_assets import ARCHIVE_BYTES
from retail_test_inputs import private_path
from artonelico_resources import decompress_lzr, read_elf_index
from asset_registry import fp_tables
from compare_battle_typography import decode_linear_indexed
from resource_profile import load_profile, validate_elf


def test_retail_disk_effect_binding():
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf')).read_bytes()
    image = validate_elf(elf, load_profile())
    call, = struct.unpack('<I', image.read(0x1C2408, 4))
    assert call == (3 << 26) | (0x156B64 >> 2)
    ordinal, _, name = struct.unpack('<III', image.read(0x4374A8, 12))
    assert ordinal == 253 and image.cstring(name, 64) == b'res/TIM/effect/disk_5.tm2\0'


def test_retail_pipe_material(tmp_path):
    data = private_path('game-data/retail-2f0a3fe2-components', 'AT1_EFFECT_DATA')
    if data is None:
        pytest.skip('requires AT1_EFFECT_DATA or AT1_PRIVATE_ROOT')
    pack_path = data / 'assets/rpk/fpack/effect.fp'
    if not pack_path.is_file() or not (data / 'boot.elf').is_file():
        pytest.skip('requires the installed retail ELF and effect FP')
    elf = (data / 'boot.elf').read_bytes()
    pack, = (row for row in fp_tables(elf, read_elf_index(elf, ARCHIVE_BYTES), load_profile())
             if row[1].name == 'fpack/effect.fp')
    ordinal, root, _, _, members = pack
    assert ordinal == 2490
    fixture = tmp_path / 'material.cpp'
    fixture.write_text(r'''
#include "at1/textured_effect_source.hpp"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>

using Bytes = std::vector<std::uint8_t>;
static Bytes read(const char *path) {
    std::ifstream f(path, std::ios::binary);
    assert(f);
    return {std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char **argv) {
    namespace source=at1::textured_effect_source;
    using Image=at1::effect_author::Image;
    assert(argc==3);
    auto tim=read(argv[1]);
    auto expected=read(argv[2]);
    const auto material=source::decode_tim2_bilinear_material(tim,7,12);
    assert(material && material->ordinal==7 && material->generation==12 && material->linear &&
           material->sampling==Image::Sampling::straight_alpha128);
    const auto image=std::get<Image::Rgba>(material->pixels);
    assert(image->width==128 && image->height==128 && image->pixels.size()*4==expected.size());
    assert(std::memcmp(image->pixels.data(),expected.data(),expected.size())==0);
    assert(!source::decode_tim2_bilinear_material(tim,7,0));
    assert(!source::decode_tim2_bilinear_material(std::span(tim).first(47),7,12));
    const auto filter=tim[48];
    tim[48]=0; // mip/nearest variants must not be silently labeled bilinear
    assert(!source::decode_tim2_bilinear_material(tim,7,12));
    tim[48]=filter;
    const auto type=tim[35];
    tim[35]=4; // not T8
    assert(!source::decode_tim2_bilinear_material(tim,7,12));
    tim[35]=type;
    const auto entry=(tim[64]&~0x18u)|((tim[64]&8u)<<1u)|((tim[64]&16u)>>1u);
    tim[0x4040+4*entry+3]=255;
    const auto raw=source::decode_tim2_bilinear_material(tim,7,13);
    assert(raw && std::get<Image::Rgba>(raw->pixels)->pixels[0][3]==255);
    assert(std::memcmp(image->pixels.data(),expected.data(),expected.size())==0); // earlier lease stays immutable
}
''')
    exe = tmp_path / 'material'
    core = Path(os.environ.get('PS2_RUNTIME_ROOT', ROOT / 'upstream/runtime/core'))
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I', ROOT / 'upstream/runtime/engine/include', '-I', core / 'engine/include',
                    '-I', core / 'runtime/include', fixture, '-o', exe], check=True, timeout=60)
    decoded = []
    with pack_path.open('rb') as stream:
        for member, name, digest in (
            (32, 'pipe_1', '06d901b6c85e8d4c5760940900655be26ef86b7cebfe4c84e65d0330c6614426'),
            (34, 'pipe_3', '46c9d24096c6d7b706d4e959d72b7b59fefb605e304ed6745e068f7462acc0c3'),
        ):
            asset = members[member]
            assert asset.name == f'res/TIM/effect/{name}.tm2.lzr'
            stream.seek(asset.offset)
            payload = decompress_lzr(stream.read(asset.size), maximum_size=17472)
            assert sha256(payload).hexdigest() == digest
            rgba, w, h = decode_linear_indexed(payload)
            assert (w, h) == (128, 128) and max(rgba[3::4]) == 128
            decoded.append(rgba)
            tim2, reference = tmp_path / f'{name}.tm2', tmp_path / f'{name}.rgba'
            tim2.write_bytes(payload)
            reference.write_bytes(rgba)
            subprocess.run([exe, tim2, reference], check=True, timeout=30)
    assert decoded[0] != decoded[1]
