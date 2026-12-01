"""Subtitle pack parsing and decoded-picture composition without retail media."""
import os
from pathlib import Path
import shlex
import subprocess


def test_native_movie_subtitles(tmp_path):
    root = Path(__file__).resolve().parents[2]
    exe = tmp_path / 'native-movie-subtitles'
    subprocess.run([*shlex.split(os.environ.get('CXX','c++')), '-std=c++20', '-O2',
                    '-Wall', '-Wextra', '-Werror', '-I'+str(root/'native'),
                    str(Path(__file__).with_name('native_movie_subtitles.cpp')),
                    '-o', str(exe)], check=True, timeout=60)
    subprocess.run([str(exe)], check=True, timeout=15)
