"""Split music must serve both file and sector consumers of the production mount."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_stream_bank_through_layout(tmp_path):
    source = os.environ.get('AT1_STREAM_AFS')
    if not source:
        pytest.skip('requires read-only retail STREAM.AFS')
    path = 'audio/STREAM/STREAM.AFS'
    bank = tmp_path / path
    bank.parent.mkdir(parents=True)
    subprocess.run([sys.executable, ROOT/'tools/install_stream_audio.py', '--source', source, '--output', bank], check=True, stdout=subprocess.DEVNULL)
    start, length = 1895225344, 703291392
    with (tmp_path/'prefix').open('wb') as f:
        f.truncate(start)
    suffix = b'after the music!'.ljust(2048, b'!')
    (tmp_path/'suffix').write_bytes(suffix)
    h = 'ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def'
    # Sparse fixture to exercise the exact admitted extent without private media duplication.
    (tmp_path/'disc.at1layout').write_text(f'AT1LAY01\n{start+length+2048}\t'+('0'*64)+f'\n0\t{start}\t'+('0'*64)+f'\tprefix\n{start}\t{length}\t{h}\t{path}\n{start+length}\t2048\t'+hashlib.sha256(suffix).hexdigest()+'\tsuffix\n')
    unit = tmp_path/'check.cpp'
    unit.write_text('''#include "at1_game_data_layout.hpp"
#include <array>
#include <cassert>
#include <fstream>
int main(int argc,char **argv) {
 ps2::at1::data::Layout l; std::string why; bool opened=l.open(argv[1],why);
 if(argc==4) {assert(!opened);return 0;} assert(opened);
 auto ent=l.components().at(1); std::ifstream oracle(argv[2],std::ios::binary);
 std::array<char,49152> file{},raw{},ref{};
 for(auto at:{0ULL,2046ULL,114233333ULL,ent.size-49152ULL}) {
  oracle.seekg(at);oracle.read(ref.data(),ref.size());assert(oracle);
  l.read_component(1,at,file.data(),file.size());l.read(ent.offset+at,raw.data(),raw.size());assert(raw==ref && file==ref);
 }
 l.read(ent.offset+ent.size-12,raw.data(),28);assert(std::string(raw.data()+12,16)=="after the music!");
}''')
    exe = tmp_path/'check'
    subprocess.run(['g++','-std=c++20','-O2','-I'+str(ROOT/'native'), unit, ROOT/'native/at1_game_data_layout.cpp','-o',exe], check=True)
    args = [exe, tmp_path/'disc.at1layout', source]
    subprocess.run(args,check=True)
    track = next(bank.glob('*.adx')); track.rename(tmp_path/'removed-track');track.symlink_to(tmp_path/'removed-track')
    subprocess.run([*args,'must-refuse-link'],check=True)
