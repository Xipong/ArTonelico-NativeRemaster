"""Compile independent native fixture translation units, then link in source order."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


def build_fixture(binary, sources, compiler, flags, link_flags, *, jobs=2, compile_timeout=240, link_timeout=90):
    with TemporaryDirectory(prefix=f'{binary.name}-objects-', dir=binary.parent) as directory:
        objects_dir = Path(directory)

        def compile_one(item):
            index, source = item
            target = objects_dir / f'{index}-{source.stem}.o'
            subprocess.run([*compiler, *flags, '-c', source, '-o', target], check=True, timeout=compile_timeout)
            return target

        with ThreadPoolExecutor(jobs) as pool:
            objects = list(pool.map(compile_one, enumerate(sources)))
        subprocess.run([*compiler, *objects, *link_flags, '-o', binary], check=True, timeout=link_timeout)
    return binary
