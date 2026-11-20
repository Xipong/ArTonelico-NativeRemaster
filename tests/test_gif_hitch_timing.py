"""Render-owner GIF hitch timing attributes nested work once, then resets."""
import os
from pathlib import Path
import subprocess


def test_nested_gif_scopes_sum_to_one_message(tmp_path):
    include = Path(__file__).resolve().parents[1] / 'upstream/runtime/runtime/include'
    exe = tmp_path / 'gif-hitch'
    source = r'''
#include "ps2/hitch.hpp"
#include <cassert>
#include <numeric>

using ps2::hitch::Clock;
using ps2::hitch::GifWork;
int main() {
    GifWork work;
    const auto from = Clock::now();
    {
        GifWork::Message message(&work, from);
        assert(GifWork::active == &work && work.stage == GifWork::other);
        {
            const GifWork::Scope clut(GifWork::clut);
            assert(work.stage == GifWork::clut);
            {
                const GifWork::Scope submit(GifWork::submit);
                assert(work.stage == GifWork::submit);
                {
                    const GifWork::Scope tile_wait(GifWork::tiles);
                    assert(work.stage == GifWork::tiles);
                }
                assert(work.stage == GifWork::submit);
            }
            assert(work.stage == GifWork::clut);
        }
        assert(work.stage == GifWork::other);
    }
    assert(!GifWork::active);
    assert(std::accumulate(work.times.begin(), work.times.end(), Clock::duration{}) == work.last - from);
    const auto old = work.times;
    {
        GifWork::Message disabled(nullptr, {});
        const GifWork::Scope unused(GifWork::submit);
        assert(!GifWork::active);
    }
    assert(work.times == old);
}
'''
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I'+str(include), '-x', 'c++', '-', '-o', str(exe)],
                   input=source, text=True, check=True, timeout=40)
    subprocess.run([str(exe)], check=True, timeout=10)
