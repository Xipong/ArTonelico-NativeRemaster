"""Compile independent native fixture translation units, then link in source order."""
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import os
from pathlib import Path
import shlex
import subprocess
from time import perf_counter
from tempfile import TemporaryDirectory
from unittest import TestCase

ROOT = Path(__file__).resolve().parents[1]
WARNINGS = ('-Wall', '-Wextra', '-Werror')
SECTIONS = ('-ffunction-sections', '-fdata-sections')
SANITIZERS = ('-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie')


def runtime_core(root=ROOT):
    """Use the same runtime checkout as the consumer's CMake build."""
    return Path(os.environ.get('PS2_RUNTIME_ROOT', root / 'upstream/runtime/core')).resolve()


def core_includes(root=ROOT):
    core = runtime_core(root)
    return tuple(core / name for name in (
        'host', 'engine/include', 'engine/vulkan/include', 'runtime/include', 'runtime/src',
        'runtime/src/iop', 'runtime/src/ipu', 'runtime/src/render', 'runtime/src/render/gpu'))


@dataclass(frozen=True)
class NativeProgram:
    """One executable recipe; pytest and standalone consumers use the same build.

    Paths are relative to the checkout, unless already absolute. The recipe is
    immutable and contains no build output, so unrelated tests never share a
    writable executable or depend on the caller's working directory.
    For Clang bitcode GC, put the entry TU in llvm_entry instead of sources.
    """
    sources: tuple
    includes: tuple = ()
    flags: tuple = ()
    link: tuple = ()
    compiler: str = 'c++'
    compiler_env: str | None = 'CXX'
    sanitize_env: str | None = None
    sdl: bool = False
    timeout: int = 120
    llvm_entry: Path | None = None

    def build(self, binary, *, jobs=2, link_timeout=None, timing=None):
        compiler = shlex.split(os.environ.get(self.compiler_env, self.compiler)
                               if self.compiler_env else self.compiler)
        if not compiler:
            raise ValueError('native fixture compiler is empty')
        flags = ['-std=c++20', *map(str, self.flags)]
        if self.sanitize_env and os.environ.get(self.sanitize_env) == '1':
            flags.extend(SANITIZERS)
        libraries = list(self.link)
        if self.sdl:
            from sdl_host_build import sdl_flags
            options, dependencies = sdl_flags()
            flags.extend(options)
            libraries.extend(dependencies)
        flags.extend('-I' + str(ROOT / path) for path in self.includes)
        flags.extend('-I' + str(path) for path in core_includes())
        # Sanitizer runtimes and threading are required at both compiler and
        # linker boundaries; linker-only switches must not reach -c with -Werror.
        libraries[:0] = [flag for flag in flags if flag.startswith(('-fsanitize=', '-Wl,'))
                          or flag in ('-pthread', '-no-pie')]
        flags = [flag for flag in flags if not flag.startswith('-Wl,') and flag != '-no-pie']
        binary = Path(binary)
        binary.parent.mkdir(parents=True, exist_ok=True)
        return build_fixture(binary, [ROOT / source for source in self.sources], compiler,
                             flags, libraries, jobs=jobs, compile_timeout=self.timeout,
                             link_timeout=self.timeout if link_timeout is None else link_timeout,
                             llvm_entry=ROOT / self.llvm_entry if self.llvm_entry else None,
                             **({'timing': timing} if timing else {}))

    def test(self, *, args=(), environment=(), expect=(), timeout=30):
        """Create a normal pytest function while leaving its C++ oracle untouched."""
        def execute(tmp_path):
            binary = self.build(tmp_path / 'native-case')
            arguments = args(tmp_path) if callable(args) else args
            run_native(binary, *arguments, environment=environment, expect=expect, timeout=timeout)
        return execute

    def fixture(self):
        """Share the immutable executable across cases in one pytest module."""
        import pytest

        @pytest.fixture(scope='module')
        def executable(tmp_path_factory):
            return self.build(tmp_path_factory.mktemp('native-program') / 'program')
        return executable


def run_native(binary, *args, environment=(), drop_prefixes=(), expect=(), timeout=30, cwd=None):
    """One subprocess boundary for CPU and GPU oracles, with complete diagnostics."""
    env = {key: value for key, value in os.environ.items() if not key.startswith(drop_prefixes)}
    env.update(environment() if callable(environment) else environment)
    result = subprocess.run([binary, *map(str, args)], capture_output=True, text=True,
                            timeout=timeout, env=env, cwd=cwd)
    assert result.returncode == 0, result.stdout + result.stderr
    for marker in expect:
        assert marker in result.stdout, result.stdout + result.stderr
    print(result.stdout, end='')
    return result


class NativeTestCase(TestCase):
    """Keep unittest case identities while sharing their native program lifetime."""
    environment = ()

    @classmethod
    def setUpClass(cls):
        directory = TemporaryDirectory(prefix='native-case-')
        cls.addClassCleanup(directory.cleanup)
        programs = (cls.program,) if isinstance(cls.program, NativeProgram) else cls.program
        cls.executables = tuple(program.build(Path(directory.name) / str(index))
                                for index, program in enumerate(programs))
        cls.executable = cls.executables[0]


def native_case(*args, cases=None, **options):
    def execute(self):
        for binary in self.executables:
            for arguments in cases if cases is not None else (args,):
                with self.subTest(program=binary.name, arguments=arguments):
                    run_native(binary, *arguments, environment=self.environment, **options)
    return execute


def compile_objects(sources, compiler, flags, objects_dir, *, jobs=2, compile_timeout=240, dependencies=False,
                    timing=None):
    """Use indexed paths so owners such as scene/state and display/state coexist."""
    # Only the source-only and ordinary GPU CI jobs opt in. Preserve original
    # dependency receipts (and all linker/retail-generated work) uncached.
    launcher = os.environ.get('NATIVE_CI_CCACHE') if not dependencies else None
    command = [launcher, *compiler] if launcher else list(compiler)

    def compile_one(item):
        index, source = item
        target = objects_dir / f'{index}-{source.stem}.o'
        dep_flags = ['-MMD', '-MF', target.with_suffix('.d')] if dependencies else []
        started = perf_counter()
        subprocess.run([*command, *flags, *dep_flags, '-c', source, '-o', target],
                       check=True, timeout=compile_timeout)
        if timing:
            timing('compile-' + source.name, perf_counter() - started)
        return target

    with ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(compile_one, enumerate(sources)))


def build_fixture(binary, sources, compiler, flags, link_flags, *, jobs=2, compile_timeout=240, link_timeout=90,
                  timing=None, llvm_entry=None):
    with TemporaryDirectory(prefix=f'{binary.name}-objects-', dir=binary.parent) as directory:
        compile_flags = [*flags, '-emit-llvm'] if llvm_entry else flags
        objects = compile_objects(sources, compiler, compile_flags, Path(directory),
                                  jobs=jobs, compile_timeout=compile_timeout,
                                  **({'timing': timing} if timing else {}))
        started = perf_counter()
        if llvm_entry:
            # COFF resolves references even in sections that --gc-sections will
            # discard. Merge the complete TUs first (including shared globals),
            # then let Clang import only what the entry needs, before COFF emission.
            module = Path(directory) / 'fixture.bc'
            imports = [arg for obj in objects for arg in ('-Xclang', '-mlink-bitcode-file', '-Xclang', obj)]
            subprocess.run([*compiler, *compile_flags, *imports, '-x', 'c++', '-c', '-', '-o', module],
                           input=b'', check=True, timeout=compile_timeout)
            objects = [*flags, '-Xclang', '-mlink-builtin-bitcode', '-Xclang', module, llvm_entry]
        subprocess.run([*compiler, *objects, *link_flags, '-o', binary], check=True, timeout=link_timeout)
        if timing:
            timing('link', perf_counter() - started)
    return binary
