"""Persistent compiler workspaces shared by the Windows build entry points.

Only source bytes that changed are replaced. CMake and Ninja retain ownership of
object, header, flag and link dependencies; the cache never substitutes a whole
old executable for the requested build. Fresh delivery directories stay separate.
"""
from __future__ import annotations

from collections.abc import Iterable
import hashlib
import json
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import shutil
import sys
import zipfile
import tempfile
import time


CACHE_VERSION = 'at1-build-workspace-v1'
_IGNORED = {'.git', '__pycache__', '.pytest_cache'}
_BYTES_PER_JOB = 1536 * 1024 * 1024


def _available_cpus() -> int:
    count = getattr(os, 'process_cpu_count', os.cpu_count)() or 1
    if hasattr(os, 'sched_getaffinity'):
        try:
            count = min(count, len(os.sched_getaffinity(0)))
        except OSError:
            pass
    try:
        quota, period = Path('/sys/fs/cgroup/cpu.max').read_text().split()
        if quota != 'max':
            count = min(count, max(1, (int(quota) + int(period) - 1) // int(period)))
    except (OSError, ValueError):
        pass
    return max(1, count)


def _available_memory() -> int | None:
    if os.name == 'nt':
        import ctypes

        class MemoryStatus(ctypes.Structure):
            _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [
                (name, ctypes.c_ulonglong) for name in
                ('total_phys', 'avail_phys', 'total_page', 'avail_page',
                 'total_virtual', 'avail_virtual', 'avail_extended')]

        status = MemoryStatus()
        status.length = ctypes.sizeof(status)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return status.avail_phys
        return None
    try:
        fields = dict(line.split(':', 1) for line in Path('/proc/meminfo').read_text().splitlines())
        available = int(fields['MemAvailable'].split()[0]) * 1024
    except (OSError, ValueError, KeyError):
        return None
    try:
        limit = Path('/sys/fs/cgroup/memory.max').read_text().strip()
        if limit != 'max':
            used = int(Path('/sys/fs/cgroup/memory.current').read_text())
            available = min(available, max(0, int(limit) - used))
    except (OSError, ValueError):
        pass
    return available


def default_jobs(requested: int | None = None) -> int:
    """Use available cores with memory headroom for the large generated units."""
    value = requested if requested is not None else os.environ.get('CMAKE_BUILD_PARALLEL_LEVEL') or None
    if value is not None:
        try:
            jobs = int(value)
        except (TypeError, ValueError) as error:
            raise ValueError('build jobs must be a positive integer') from error
        if jobs < 1:
            raise ValueError('build jobs must be a positive integer')
        return jobs
    count = _available_cpus()
    available = _available_memory()
    return count if available is None else max(1, min(count, available // _BYTES_PER_JOB))


def workspace_key(identity: dict) -> str:
    """Separate compiler/SDK configurations while sharing across source commits."""
    payload = json.dumps({'format': CACHE_VERSION, 'identity': identity}, sort_keys=True,
                         separators=(',', ':')).encode('utf-8')
    return hashlib.sha256(payload).hexdigest()[:20]


def _same_bytes(left: Path, right: Path) -> bool:
    if not right.is_file() or right.is_symlink() or left.stat().st_size != right.stat().st_size:
        return False
    with left.open('rb') as a, right.open('rb') as b:
        while True:
            chunk = a.read(1024 * 1024)
            if chunk != b.read(1024 * 1024):
                return False
            if not chunk:
                return True


def sync_tree(source: Path, destination: Path, names: Iterable[str] | None = None) -> dict:
    """Mirror a dedicated source subtree without touching identical-file mtimes.

    Changed bytes receive a current timestamp, even when the incoming checkout
    has older mtimes than cached objects. Removed sources are removed here too,
    so CMake globs cannot silently keep compiling a deleted generated unit.
    """
    destination = Path(destination)
    if destination.is_symlink():
        raise ValueError('cache source directory is symlinked: ' + str(destination))
    source, destination = Path(source).resolve(), destination.resolve()
    if not source.is_dir():
        raise ValueError('missing source tree: ' + str(source))
    if source == destination or source in destination.parents or destination in source.parents:
        raise ValueError('source and cache source directories must not overlap')
    if names is None:
        names = [p.relative_to(source).as_posix() for p in source.rglob('*')
                 if not any(part in _IGNORED for part in p.relative_to(source).parts)
                 and (p.is_file() or p.is_symlink())]
    selected = {}
    for name in sorted(set(names)):
        relative = PurePosixPath(name)
        if (not relative.parts or relative.is_absolute() or '..' in relative.parts
                or '\\' in name or ':' in name or relative.as_posix() != name):
            raise ValueError('invalid relative source path: ' + name)
        path = source / name
        if path.is_symlink() or not path.is_file() or not path.resolve().is_relative_to(source):
            raise ValueError('source is missing, symlinked or outside its tree: ' + name)
        selected[name] = path
    destination.mkdir(parents=True, exist_ok=True)
    stats = {'copied': 0, 'unchanged': 0, 'removed': 0}
    # This directory contains only the staged source subtree, never build objects.
    for path in sorted(destination.rglob('*'), key=lambda p: len(p.parts), reverse=True):
        name = path.relative_to(destination).as_posix()
        if path.is_symlink() or (path.is_file() and name not in selected):
            path.unlink()
            stats['removed'] += 1
        elif path.is_dir():
            try:
                path.rmdir()
            except OSError:
                pass
    for name, path in selected.items():
        target = destination / name
        if _same_bytes(path, target):
            stats['unchanged'] += 1
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(prefix='.at1-sync-', dir=target.parent, delete=False) as stream:
            temporary = Path(stream.name)
            try:
                with path.open('rb') as original:
                    shutil.copyfileobj(original, stream, length=1024 * 1024)
            except BaseException:
                stream.close()
                temporary.unlink(missing_ok=True)
                raise
        try:
            temporary.chmod(path.stat().st_mode & 0o777)
            # Do not copy source mtime: restored/checked-out bytes can be older
            # than objects compiled from the previous content at this path.
            os.replace(temporary, target)
        finally:
            temporary.unlink(missing_ok=True)
        stats['copied'] += 1
    return stats


class Workspace:
    """One locked, self-contained Ninja workspace for a toolchain configuration."""

    def __init__(self, root: Path, identity: dict):
        self.cache_root = Path(root).resolve()
        self.key = workspace_key(identity)
        self.identity = identity
        self.root = self.cache_root / self.key
        self.source = self.root / 'source'
        self.generated = self.root / 'generated'
        self.build = self.root / 'build'
        self.wait_seconds = 0.0
        self.reused = False
        self._lock = None

    def __enter__(self):
        self.cache_root.mkdir(parents=True, exist_ok=True)
        self._lock = (self.cache_root / (self.key + '.lock')).open('a+b')
        started = time.monotonic()
        try:
            if os.name == 'nt':
                import msvcrt
                if self._lock.seek(0, os.SEEK_END) == 0:
                    self._lock.write(b'\0')
                    self._lock.flush()
                while True:
                    self._lock.seek(0)
                    try:
                        msvcrt.locking(self._lock.fileno(), msvcrt.LK_NBLCK, 1)
                        break
                    except OSError as error:
                        if error.errno not in (13, 36):
                            raise
                        time.sleep(0.1)
            else:
                import fcntl
                fcntl.flock(self._lock, fcntl.LOCK_EX)
            self.wait_seconds = round(time.monotonic() - started, 3)
            self.reused = (self.build / 'build.ninja').is_file()
            for path in (self.source, self.generated, self.build):
                path.mkdir(parents=True, exist_ok=True)
            (self.root / 'workspace.json').write_text(json.dumps(
                {'format': CACHE_VERSION, 'identity': self.identity}, indent=2) + '\n', encoding='utf-8')
            return self
        except BaseException:
            self._lock.close()
            self._lock = None
            raise

    def __exit__(self, exc_type, exc_value, traceback):
        if self._lock is not None:
            # Closing releases either OS lock, including when compilation failed.
            self._lock.close()
            self._lock = None



def _file_sha256(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def _raw_inventory(root: Path) -> dict[str, str]:
    """The EE translator emits a flat directory of source files."""
    if root.is_symlink() or not root.is_dir():
        raise ValueError('invalid raw translation directory: ' + str(root))
    result = {}
    for path in sorted(root.iterdir()):
        if path.is_symlink() or not path.is_file():
            raise ValueError('unexpected raw translation member: ' + str(path))
        result[path.name] = _file_sha256(path)
    return result


def translate_raw(translator: Path, elf: Path, entries: Path, flags: Iterable[str],
                  output: Path, run, *, cache: Path | None = None) -> dict:
    """Reuse only exact, verified EE translation; always run native transforms.

    The caller holds its persistent workspace lock. Keep one raw snapshot per
    workspace, not a new full source tree per commit. Copy into the fresh run
    so an instrumenter cannot mutate another build's inputs.
    """
    flags = list(flags)
    command = [str(translator), str(elf), '--entries', str(entries), *flags,
               '--out', str(output)]
    if cache is None:
        run(command)
        return {'mode': 'disabled'}

    initial = _raw_inventory(output) if output.exists() else {}

    def identity():
        return {
            'format': 'at1-raw-ee-translation-v1',
            'translator': _file_sha256(translator),
            'elf': _file_sha256(elf),
            'entries': _file_sha256(entries),
            'flags': flags,
            'initial_files': initial,
            # Countdown codegen and the process loader affect the translator output.
            'environment': {name: os.environ.get(name) for name in (
                'PS2_EE_COUNTDOWN', 'LD_LIBRARY_PATH',
                'LD_PRELOAD')},
        }

    inputs = identity()
    cache.mkdir(parents=True, exist_ok=True)
    stored = cache / 'generated'
    manifest = cache / 'receipt.json'
    try:
        record = json.loads(manifest.read_text(encoding='utf-8'))
        valid = (isinstance(record, dict) and record.get('inputs') == inputs
                 and isinstance(record.get('files'), dict)
                 and any(name.endswith('.cpp') for name in record['files'])
                 and _raw_inventory(stored) == record['files'])
    except (OSError, ValueError, KeyError, TypeError):
        valid = False
    if valid:
        sync_tree(stored, output, names=record['files'])
        if _raw_inventory(output) != record['files'] or identity() != inputs:
            raise RuntimeError('raw translation inputs changed during cache restore')
        return {'mode': 'hit'}

    # Invalidate the previous receipt before replacing its snapshot. A failed
    # translation or interrupted copy can never advertise a completed entry.
    manifest.unlink(missing_ok=True)
    run(command)
    files = _raw_inventory(output)
    if not any(name.endswith('.cpp') for name in files):
        raise RuntimeError('EE translator produced no C++ sources')
    if identity() != inputs:
        raise RuntimeError('raw translation inputs changed during generation')
    if stored.is_symlink():
        stored.unlink()
    sync_tree(output, stored, names=files)
    if _raw_inventory(stored) != files or identity() != inputs:
        raise RuntimeError('raw translation inputs changed during cache publication')
    with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=cache,
                                     prefix='.raw-', delete=False) as stream:
        temporary = Path(stream.name)
        try:
            json.dump({'inputs': inputs, 'files': files}, stream, sort_keys=True)
        except BaseException:
            stream.close()
            temporary.unlink(missing_ok=True)
            raise
    try:
        os.replace(temporary, manifest)
    finally:
        temporary.unlink(missing_ok=True)
    return {'mode': 'miss'}


def _transform_identity(project, elf):
    # These producers read local Python modules and JSON profiles. Native/adapter
    # source dependencies are declared by each producer in its own output receipt.
    files = {}
    for pattern in ('tools/*.py', 'config/**/*.json'):
        for path in project.glob(pattern):
            if path.resolve() != path:
                raise ValueError('symlinked transform dependency: ' + str(path))
            files[path.relative_to(project).as_posix()] = _file_sha256(path)
    return {'sources': files, 'elf': _file_sha256(elf), 'python': sys.version,
            'platform': sys.platform, 'interpreter': _file_sha256(Path(sys.executable))}


class TransformCache:
    """One delta archive per native stage, under the compiler workspace lock."""

    def __init__(self, directory, project, runtime, elf):
        self.directory = directory
        self.project = project.resolve()
        self.runtime = runtime.resolve()
        self.elf = elf
        self.identity = _transform_identity(self.project, elf)
        self.hits = []
        self.pending = {}
        self.dependencies = {}
        self.previous_tree = None
        self.previous_files = None

    def _dependencies_match(self, mode, receipt):
        # Producers bind their C++ inputs. Some read a separately staged runtime.
        observed = {}
        for field in ('module', 'module_sources', 'adapter_sources'):
            for name, digest in receipt.get(field, {}).items():
                if field == 'module':
                    name = 'native/' + name
                root = self.project
                if mode in ('resource', 'controller', 'card', 'movie_file') and name.startswith('upstream/runtime/'):
                    root = self.runtime
                    name = name.removeprefix('upstream/runtime/')
                path = root / name
                if path.resolve() != path or not path.is_relative_to(root) or not path.is_file():
                    return False
                if _file_sha256(path) != digest:
                    return False
                observed[path] = digest
        if any(self.dependencies.get(path, digest) != digest for path, digest in observed.items()):
            raise RuntimeError('native source changed between transform stages: ' + mode)
        self.dependencies.update(observed)
        return True

    def run(self, mode, source, output, receipt_name, binding, produce):
        # A successor consumes the preceding output already hashed here. Both
        # cache paths recheck the complete input tree before committing their result.
        before = self.previous_files if source == self.previous_tree else _raw_inventory(source)
        key = self._stage_key(mode, before, receipt_name, binding)
        archive = self.directory / (mode + '.zip')
        if os.path.lexists(output) or (binding is not None and os.path.lexists(binding)):
            raise FileExistsError('native stage requires fresh output')
        restored = self._restore(mode, archive, key, source, output, receipt_name, binding, before)
        if restored is not None:
            self.previous_tree, self.previous_files = output, restored
            self.hits.append(mode)
            return
        produce()
        receipt = json.loads((output / receipt_name).read_bytes())
        if not self._dependencies_match(mode, receipt):
            raise RuntimeError('native transform source bindings changed: ' + mode)
        after = _raw_inventory(output)
        if _raw_inventory(source) != before:
            raise RuntimeError('native transform inputs changed: ' + mode)
        self.directory.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=self.directory) as scratch:
            candidate = Path(scratch) / 'stage.zip'
            with zipfile.ZipFile(candidate, 'w', strict_timestamps=False) as stored:
                for name, digest in after.items():
                    if digest != before.get(name):
                        stored.write(output / name, 'delta/' + name)
                sidecar = None
                if binding is not None:
                    sidecar = _file_sha256(binding)
                    stored.write(binding, 'binding')
                stored.writestr('stage.json', json.dumps({'key': key, 'files': after, 'binding': sidecar}))
            pending = archive.with_suffix('.pending')
            os.replace(candidate, pending)
            self.pending[pending] = archive
        self.previous_tree, self.previous_files = output, after

    def _stage_key(self, mode, before, receipt_name, binding):
        identity = [self.identity, mode, before, receipt_name, binding is not None]
        return hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()

    def _load_stage(self, mode, archive, key, receipt_name, binding, before):
        """Verify the existing cache format and return only the changed bytes."""
        try:
            with zipfile.ZipFile(archive) as stored:
                record = json.loads(stored.read('stage.json'))
                if record['key'] != key:
                    return None
                files = record['files']
                changed = {}
                for name, digest in files.items():
                    if (not name or name in ('.', '..') or '/' in name or '\\' in name
                            or ':' in name or PureWindowsPath(name).is_reserved()):
                        return None
                    if before.get(name) != digest:
                        body = stored.read('delta/' + name)
                        if hashlib.sha256(body).hexdigest() != digest:
                            return None
                        changed[name] = body
                sidecar = None
                if binding is not None:
                    sidecar = stored.read('binding')
                    if hashlib.sha256(sidecar).hexdigest() != record['binding']:
                        return None
                if not self._dependencies_match(mode, json.loads(changed[receipt_name])):
                    return None
                return files, changed, sidecar
        except (OSError, EOFError, ValueError, KeyError, TypeError, AttributeError,
                zipfile.BadZipFile):
            return None

    @staticmethod
    def _write_tree(tree, files, changed, source):
        for name, digest in files.items():
            body = changed.get(name)
            if body is None:
                body = (source / name).read_bytes()
                if hashlib.sha256(body).hexdigest() != digest:
                    raise RuntimeError('native transform inputs changed during restore')
            (tree / name).write_bytes(body)

    def _restore(self, mode, archive, key, source, output, receipt_name, binding, before):
        loaded = self._load_stage(mode, archive, key, receipt_name, binding, before)
        if loaded is None:
            return None
        files, changed, sidecar = loaded
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output.parent) as scratch:
            tree = Path(scratch) / 'tree'
            tree.mkdir()
            self._write_tree(tree, files, changed, source)
            if _raw_inventory(source) != before:
                raise RuntimeError('native transform inputs changed during restore: ' + mode)
            tree.rename(output)
            if binding is not None:
                try:
                    with binding.open('xb') as stream:
                        stream.write(sidecar)
                except BaseException:
                    shutil.rmtree(output)
                    raise
        return files

    def restore_chain(self, source, output, stages):
        """On a complete hit, apply the verified deltas and materialize only once.

        A selective miss still uses the normal stage path with independent cache
        hits. Neither path compiles against cache-owned files or trusts mtimes.
        """
        stages = tuple(stages)
        if not stages or os.path.lexists(output) or any(
                binding is not None and os.path.lexists(binding) for _, _, binding in stages):
            return False
        if not all((self.directory / (mode + '.zip')).is_file() for mode, _, _ in stages):
            return False
        previous_dependencies = self.dependencies.copy()
        raw = files = _raw_inventory(source)
        changed = {}
        sidecars = {}
        receipts = {}
        for mode, receipt, binding in stages:
            key = self._stage_key(mode, files, receipt, binding)
            loaded = self._load_stage(mode, self.directory / (mode + '.zip'), key, receipt, binding, files)
            if loaded is None:
                self.dependencies = previous_dependencies
                return False
            files, delta, sidecar = loaded
            changed.update(delta)
            # Omitted members have been deleted. If a later stage adds the same
            # name back, it must appear as a new verified delta.
            if changed.keys() - files.keys():
                changed = {name: body for name, body in changed.items() if name in files}
            receipts[receipt] = files[receipt]
            if binding is not None:
                sidecars[binding] = sidecar
        # The callers validate individual stage receipts too. Only pass the
        # final tree as their source when each receipt survives unmodified.
        if any(files.get(name) != digest for name, digest in receipts.items()):
            self.dependencies = previous_dependencies
            return False
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output.parent) as scratch:
            tree = Path(scratch) / 'tree'
            tree.mkdir()
            self._write_tree(tree, files, changed, source)
            if _raw_inventory(source) != raw:
                raise RuntimeError('native transform inputs changed during chain restore')
            self.verify()
            published = []
            try:
                for path, body in sidecars.items():
                    with path.open('xb') as stream:
                        published.append(path)
                        stream.write(body)
                tree.rename(output)
            except BaseException:
                for path in published:
                    path.unlink(missing_ok=True)
                raise
        self.hits.extend(mode for mode, _, _ in stages)
        return True

    def verify(self):
        if (_transform_identity(self.project, self.elf) != self.identity
                or any(not path.is_file() or path.resolve() != path or _file_sha256(path) != digest
                       for path, digest in self.dependencies.items())):
            raise RuntimeError('native transform dependencies changed during generation')
        for pending, archive in self.pending.items():
            os.replace(pending, archive)
        self.pending.clear()
