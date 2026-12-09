"""Compile independent native fixture translation units, then link in source order."""
from concurrent.futures import ThreadPoolExecutor
import subprocess


def build_fixture(binary, sources, compiler, flags, link_flags, *, jobs=2, compile_timeout=240, link_timeout=90):
    def compile_one(source):
        target = binary.with_name(source.stem + '.o')
        subprocess.run([*compiler, *flags, '-c', source, '-o', target], check=True, timeout=compile_timeout)
        return target

    with ThreadPoolExecutor(jobs) as pool:
        objects = list(pool.map(compile_one, sources))
    subprocess.run([*compiler, *objects, *link_flags, '-o', binary], check=True, timeout=link_timeout)
    return binary
