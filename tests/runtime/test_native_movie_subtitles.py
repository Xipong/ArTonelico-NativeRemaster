"""Subtitle pack parsing and decoded-picture composition without retail media."""
from native_fixture_build import NativeProgram, WARNINGS


test_native_movie_subtitles = NativeProgram(
    ('tests/runtime/native_movie_subtitles.cpp',),
    includes=('native',),
    flags=('-O2', *WARNINGS),
    timeout=60,
).test(timeout=15)
