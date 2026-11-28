"""Differential test of production CSC byte reader, with deterministic DMA starvation."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'upstream/runtime/runtime/src/ipu/ipu.cpp'

def function(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

class CscBytes(unittest.TestCase):
    def test_differential(self):
        source = SOURCE.read_text()
        cxx = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
        if not cxx:
            self.skipTest('C++ compiler unavailable')
        harness = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>
std::vector<std::uint8_t> g_in, feed;
std::vector<std::size_t> fetches;
std::size_t g_bit, cursor, limit;
struct NeedData {};
bool have(std::size_t bits) {
    if (g_in.size()*8 >= g_bit+bits) return true;
    fetches.push_back(g_bit);
    if (cursor == limit) return false;
    auto end = std::min(limit, cursor+16);
    g_in.insert(g_in.end(),feed.begin()+cursor,feed.begin()+end);
    cursor=end;
    return g_in.size()*8 >= g_bit+bits;
}
'''
        for signature in ('inline std::uint32_t bits_at(', 'std::uint32_t peek(',
                          'std::uint32_t get(', 'inline std::size_t bits_left(',
                          'void get_bytes('):
            harness += function(source, signature) + '\n'
        harness += r'''
struct Result {
    std::vector<std::uint8_t> out, input;
    std::vector<std::size_t> fetch;
    std::size_t bit, consumed;
    bool ok;
    bool operator==(const Result&) const = default;
};
Result run(bool bulk, unsigned offset, unsigned initial, unsigned allowed, unsigned size) {
    g_in.assign(feed.begin(),feed.begin()+initial);
    cursor=initial; limit=allowed; g_bit=offset; fetches.clear();
    std::vector<std::uint8_t> out(size,0xcd);
    bool ok=true;
    try {
        if (bulk) get_bytes(out.data(),size);
        else for(auto& x:out) x=static_cast<std::uint8_t>(get(8));
    } catch(const NeedData&) { ok=false; }
    return {out,g_in,fetches,g_bit,cursor,ok};
}
int main() {
    feed.resize(800);
    std::uint32_t rng=81231;
    for(auto& b:feed) { rng=rng*1664525+1013904223; b=rng>>24; }
    unsigned cases=0;
    for(unsigned offset=0;offset<8;++offset)
    for(unsigned initial: {0u,1u,15u,16u,17u,383u,384u,385u,768u})
    for(unsigned extra: {0u,1u,15u,16u,17u,383u,384u,385u})
    for(unsigned size: {0u,1u,15u,16u,17u,383u,384u,385u,768u}) {
        unsigned allowed=std::min(800u,initial+extra);
        auto plain=run(false,offset,initial,allowed,size);
        auto bulk=run(true,offset,initial,allowed,size);
        assert(plain==bulk);
        // Retrying the rolled-back atomic macroblock with all bytes now available.
        if(!bulk.ok) assert(run(false,offset,bulk.input.size(),800,size)==
                            run(true,offset,bulk.input.size(),800,size));
        ++cases;
    }
    std::cout << cases << " byte-reader cases match (including rollback retries)\n";
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'test.cpp'
            exe = Path(tmp) / 'test'
            src.write_text(harness)
            subprocess.run([cxx, '-std=c++20', '-O2', str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_wiring(self):
        source = SOURCE.read_text()
        csc = source[source.index('case kCsc:'):source.index('case kSetth:')]
        self.assertIn('get_bytes(raw, sizeof raw);', csc)
        self.assertIn('atomic([&]', csc)
        self.assertIn('convert(raw, (cmd >> 27) & 1u);', csc)
        self.assertIn('commit();', csc)

if __name__ == '__main__':
    unittest.main()
