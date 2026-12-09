"""Compile independent native fixture translation units, then link in source order."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


def compile_objects(sources, compiler, flags, objects_dir, *, jobs=2, compile_timeout=240, dependencies=False):
    """Use indexed paths so owners such as scene/state and display/state coexist."""
    def compile_one(item):
        index, source = item
        target = objects_dir / f'{index}-{source.stem}.o'
        dep_flags = ['-MMD', '-MF', target.with_suffix('.d')] if dependencies else []
        subprocess.run([*compiler, *flags, *dep_flags, '-c', source, '-o', target],
                       check=True, timeout=compile_timeout)
        return target

    with ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(compile_one, enumerate(sources)))


def build_fixture(binary, sources, compiler, flags, link_flags, *, jobs=2, compile_timeout=240, link_timeout=90):
    with TemporaryDirectory(prefix=f'{binary.name}-objects-', dir=binary.parent) as directory:
        objects = compile_objects(sources, compiler, flags, Path(directory),
                                  jobs=jobs, compile_timeout=compile_timeout)
        subprocess.run([*compiler, *objects, *link_flags, '-o', binary], check=True, timeout=link_timeout)
    return binary
