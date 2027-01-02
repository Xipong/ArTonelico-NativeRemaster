"""Check installed ADX oracles and admission through the production mount."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest
from native_fixture_build import runtime_core

ROOT = Path(__file__).resolve().parents[2]


def test_stream_bank_through_layout(tmp_path):
    source = os.environ.get('AT1_STREAM_AFS')
    if not source:
        pytest.skip('requires read-only retail STREAM.AFS')
    path = 'audio/STREAM/STREAM.AFS'
    split = tmp_path / 'split'
    raw = tmp_path / 'raw'
    bank = split / path
    bank.parent.mkdir(parents=True)
    subprocess.run([sys.executable, ROOT/'tools/install_stream_audio.py', '--source', source, '--output', bank], check=True, stdout=subprocess.DEVNULL)
    start, length = 1895225344, 703291392
    suffix = b'after the music!'.ljust(2048, b'!')
    h = 'ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def'
    # Sparse fixture to exercise the exact admitted extent without private media duplication.
    layout = (f'AT1LAY01\n{start+length+2048}\t'+('0'*64)+f'\n0\t{start}\t'+('0'*64)+
              f'\t_disc/prefix.bin\n{start}\t{length}\t{h}\t{path}\n{start+length}\t2048\t'+
              hashlib.sha256(suffix).hexdigest()+'\taudio/suffix.bin\n')
    raw_archive = raw / path
    raw_archive.parent.mkdir(parents=True)
    for root in (split, raw):
        (root / '_disc').mkdir()
        with (root/'_disc/prefix.bin').open('wb') as f:
            f.truncate(start)
        (root/'audio/suffix.bin').write_bytes(suffix)
        (root/'disc.at1layout').write_bytes(layout.encode('ascii'))

    members = (0, 17, 114, 120)
    with raw_archive.open('wb') as file:
        file.truncate(length)
    unit = tmp_path/'check.cpp'
    unit.write_text('''#include "at1_game_data_layout.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string_view>
unsigned u32(const unsigned char *p) {
 return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
        std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}
int main(int argc,char **argv) {
 assert(argc==4);
 ps2::at1::data::Layout l; std::string why; bool opened=l.open(argv[1],why);
 const std::string_view mode=argv[3];
 if(mode=="refuse") {assert(!opened);return 0;} assert(opened);
 std::ifstream oracle(argv[2],std::ios::binary);
 std::array<unsigned char, 2048> table{};
 oracle.read(reinterpret_cast<char *>(table.data()), table.size()); assert(oracle);
 for(const std::uint32_t member:{MEMBER_ORDINALS}) {
  const auto start=u32(table.data()+8+member*8), size=u32(table.data()+12+member*8);
  const auto source=l.open_stream_member(member);
  assert(source.read && source.size==size);
  std::array<char,61> actual{}, expected{};
  for(auto offset:{0u,size/2,size-61}) {
   oracle.seekg(start+offset); oracle.read(expected.data(),expected.size()); assert(oracle);
   source.read(offset,actual.data(),actual.size()); assert(actual==expected);
  }
  source.read(size,nullptr,0);
  try {source.read(size,actual.data(),1); assert(false);}
  catch(const std::runtime_error &) {}
 }
 assert(!l.open_stream_member(121).read);
}'''.replace('MEMBER_ORDINALS', ','.join(map(str, members))))
    exe = tmp_path/'check'
    subprocess.run(['g++','-std=c++20','-O2','-I'+str(ROOT/'native'), '-I', runtime_core()/'runtime/include',
                    unit, ROOT/'native/at1_game_data_layout.cpp','-o',exe], check=True)
    args = [exe, split/'disc.at1layout', source]
    subprocess.run([*args,'split'],check=True)
    raw_args = [exe, raw/'disc.at1layout', source]
    subprocess.run([*raw_args,'refuse'],check=True)
    track = next(bank.glob('*.adx')); track.rename(tmp_path/'removed-track');track.symlink_to(tmp_path/'removed-track')
    subprocess.run([*args,'refuse'],check=True)


def test_ordinal_opens_installed_track_with_only_a_cue_catalog(tmp_path):
    path = 'audio/STREAM/STREAM.AFS'
    bank = tmp_path / path
    bank.mkdir(parents=True)
    catalog = bytearray()
    for member in range(121):
        name = f'track{member:03}.adx'
        payload = bytes([member]) * (member + 1)
        (bank / name).write_bytes(payload)
        catalog.extend(struct.pack('<I32s', len(payload), name.encode('ascii')))
    (bank / 'tracks.at1').write_bytes(catalog)
    layout = tmp_path / 'disc.at1layout'
    start, size = 1895225344, 703291392
    manifest = (f'AT1LAY01\n{start+size}\t{"0"*64}\n'
                f'0\t{start}\t{"0"*64}\t_disc/gap-0.bin\n'
                f'{start}\t{size}\ted962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def\t{path}\n')
    layout.write_bytes(manifest.encode('ascii'))
    unit = tmp_path / 'music.cpp'
    unit.write_text('''#include "at1_game_data_layout.hpp"
#include <cassert>
int main(int argc, char **argv) {
    ps2::at1::data::Layout game;
    std::string error;
    if (argc == 3) { assert(!game.open(argv[1], error)); return 0; }
    assert(game.open(argv[1], error));
    for (unsigned member = 0; member < 121; ++member) {
        const auto source = game.open_stream_member(member);
        assert(source.read && source.size == member + 1);
        unsigned char last{};
        source.read(member, &last, 1);
        assert(last == member);
    }
    const auto held = game.open_stream_member(37);
    assert(!game.open(std::string(argv[1]) + ".missing", error));
    assert(!game.open_stream_member(37).read);
    unsigned char last{};
    held.read(37, &last, 1);
    assert(last == 37);
}''')
    exe = tmp_path / 'check'
    subprocess.run(['g++', '-std=c++20', '-I', ROOT/'native', '-I', runtime_core()/'runtime/include',
                    unit, ROOT/'native/at1_game_data_layout.cpp',
                    '-o', exe], check=True)
    subprocess.run([exe, layout], check=True)
    (bank / 'track037.adx').write_bytes(b'bad length')
    subprocess.run([exe, layout, 'reject'], check=True)
