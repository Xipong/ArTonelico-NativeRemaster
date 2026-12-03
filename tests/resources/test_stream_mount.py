"""Split music must serve both file and sector consumers of the production mount."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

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
              f'\tprefix\n{start}\t{length}\t{h}\t{path}\n{start+length}\t2048\t'+
              hashlib.sha256(suffix).hexdigest()+'\tsuffix\n')
    raw_archive = raw / path
    raw_archive.parent.mkdir(parents=True)
    for root in (split, raw):
        with (root/'prefix').open('wb') as f:
            f.truncate(start)
        (root/'suffix').write_bytes(suffix)
        (root/'disc.at1layout').write_text(layout)

    # Keep only the authenticated AFS index and the exact ADX spans this
    # fixture reads. This uses the production raw held-file path without a
    # second physical copy of all 703 MB of original music.
    members = (0, 17, 114, 120)
    with Path(source).open('rb') as oracle, raw_archive.open('wb') as sparse:
        header = oracle.read(2048)
        sparse.truncate(length)
        sparse.write(header)
        for ordinal in members:
            at, size = struct.unpack_from('<II', header, 8 + ordinal * 8)
            for offset in (0, size // 2, size - 61):
                oracle.seek(at + offset)
                sparse.seek(at + offset)
                sparse.write(oracle.read(61))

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
 if(mode=="invalid-header") {assert(l.stream_member_size(0)==0);return 0;}
 auto ent=l.components().at(1); std::ifstream oracle(argv[2],std::ios::binary);
 std::array<unsigned char, 2048> table{};
 oracle.read(reinterpret_cast<char *>(table.data()), table.size()); assert(oracle);
 for(const std::uint32_t member:{MEMBER_ORDINALS}) {
  const auto start=u32(table.data()+8+member*8), size=u32(table.data()+12+member*8);
  assert(l.stream_member_size(member)==size);
  std::array<char,61> actual{}, expected{};
  for(auto offset:{0u,size/2,size-61}) {
   oracle.seekg(start+offset); oracle.read(expected.data(),expected.size()); assert(oracle);
   l.read_stream_member(member,offset,actual.data(),actual.size()); assert(actual==expected);
  }
  l.read_stream_member(member,size,nullptr,0);
  try {l.read_stream_member(member,size,actual.data(),1); assert(false);}
  catch(const std::runtime_error &) {}
 }
 assert(l.stream_member_size(121)==0);
 if(mode=="raw") return 0;
 std::array<char,49152> file{},raw{},ref{};
 for(auto at:{0ULL,2046ULL,114233333ULL,ent.size-49152ULL}) {
  oracle.seekg(at);oracle.read(ref.data(),ref.size());assert(oracle);
  l.read_component(1,at,file.data(),file.size());l.read(ent.offset+at,raw.data(),raw.size());assert(raw==ref && file==ref);
 }
 l.read(ent.offset+ent.size-12,raw.data(),28);assert(std::string(raw.data()+12,16)=="after the music!");
}'''.replace('MEMBER_ORDINALS', ','.join(map(str, members))))
    exe = tmp_path/'check'
    subprocess.run(['g++','-std=c++20','-O2','-I'+str(ROOT/'native'), unit, ROOT/'native/at1_game_data_layout.cpp','-o',exe], check=True)
    args = [exe, split/'disc.at1layout', source]
    subprocess.run([*args,'split'],check=True)
    raw_args = [exe, raw/'disc.at1layout', source]
    subprocess.run([*raw_args,'raw'],check=True)
    with raw_archive.open('r+b') as corrupt:
        # Keep the extent sizes unchanged while invalidating the raw index.
        corrupt.write(b'\0')
    subprocess.run([*raw_args,'invalid-header'],check=True)
    track = next(bank.glob('*.adx')); track.rename(tmp_path/'removed-track');track.symlink_to(tmp_path/'removed-track')
    subprocess.run([*args,'refuse'],check=True)
