#!/usr/bin/env python3
"""Capture/check an exact source subtree inside a Git worktree, without writes.

The snapshot covers the current source files, including nonignored untracked
files. It identifies the complete content consumed by the native build.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess

FORMAT = 'at1-source-tree-v1'
FIELDS = {'format', 'base_revision', 'root_prefix', 'files', 'diff_sha256'}
SHA256 = re.compile(r'[0-9a-f]{64}')
GIT_OBJECT = re.compile(r'[0-9a-f]{40}(?:[0-9a-f]{24})?')


def _path(path):
    path = Path(os.path.abspath(os.fspath(path)))
    for part in (path, *path.parents):
        if part.is_symlink():
            raise ValueError('source binding path traverses a symlink: ' + str(part))
    return path


def _name(value, *, empty=False):
    if not isinstance(value, str) or (not value and not empty):
        raise ValueError('invalid source binding relative path')
    if value and (value.startswith('/') or '\\' in value or ':' in value
                  or any(part in ('', '.', '..') for part in value.split('/'))
                  or any(ord(ch) < 32 or ord(ch) == 127 for ch in value)):
        raise ValueError('unsafe/ambiguous source binding relative path: ' + repr(value))
    return value


def _git(root, *arguments, input_bytes=None, accepted=(0,)):
    environment = os.environ.copy()
    environment['GIT_OPTIONAL_LOCKS'] = '0'
    result = subprocess.run(
        ['git', '-c', 'core.filemode=true', '-c', 'core.quotePath=true',
         '-c', 'diff.ignoreSubmodules=none', '-c', 'diff.autoRefreshIndex=false',
         '-C', str(root), *arguments],
        input=input_bytes, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        timeout=60, env=environment)
    if result.returncode not in accepted:
        raise ValueError('cannot inspect source Git worktree: '
                         + result.stderr.decode('utf-8', errors='replace').strip())
    return result.stdout


def _records(raw):
    if not raw:
        return []
    if not raw.endswith(b'\0'):
        raise ValueError('unterminated Git source inventory')
    try:
        return raw[:-1].decode('utf-8', errors='strict').split('\0')
    except UnicodeDecodeError as exc:
        raise ValueError('source paths must be UTF-8') from exc


def _tracked(raw, *, index):
    result = {}
    for record in _records(raw):
        fields, separator, path = record.partition('\t')
        parts = fields.split(' ')
        _name(path)
        if not separator or len(parts) != 3 or path in result:
            raise ValueError('ambiguous Git source inventory')
        mode = parts[0]
        kind, oid = (parts[2], parts[1]) if index else (parts[1], parts[2])
        if mode == '160000' and path == 'core' and kind == ('0' if index else 'commit') and GIT_OBJECT.fullmatch(oid):
            result[path] = oid
            continue
        if mode not in ('100644', '100755'):
            raise ValueError('source symlink/submodule/nonregular entry: ' + path)
        if kind != ('0' if index else 'blob') or not GIT_OBJECT.fullmatch(oid):
            raise ValueError('unmerged or invalid source index entry: ' + path)
        result[path] = mode
    return result


def _check_filesystem(root, names, *, gitlinks=()):
    """Git omits FIFOs/sockets from --others; they must not become source silently."""
    known = set(names)
    parents = {parent.as_posix() for name in names for parent in Path(name).parents
               if parent.as_posix() != '.'}

    inventoried = known | parents

    def ignored(paths):
        if not paths:
            return set()
        return set(_records(_git(root, 'check-ignore', '--no-index', '-z', '--stdin',
                                 input_bytes=('\0'.join(paths) + '\0').encode('utf-8'),
                                 accepted=(0, 1))))

    def onerror(error):
        raise ValueError('cannot enumerate source directory') from error

    for current, directories, files in os.walk(root, followlinks=False, onerror=onerror):
        directory = Path(current)
        relative = lambda name: (directory / name).relative_to(root).as_posix()
        # Every parent of an inventoried file must be traversed, even if an
        # ignore rule matches it. Only paths outside this inventory need Git
        # to decide whether to prune/validate them.
        unknown = [relative(name) for name in (*directories, *files)
                   if name != '.git' and relative(name) not in inventoried]
        excluded = ignored(unknown)
        directories[:] = [name for name in directories
                          if name != '.git' and relative(name) not in excluded and relative(name) not in gitlinks]
        for name in unknown:
            if name in excluded:
                continue
            _name(name)
            path = root / name
            if path.is_symlink():
                raise ValueError('source path traverses a symlink: ' + name)
            mode = path.stat(follow_symlinks=False).st_mode
            if stat.S_ISDIR(mode):
                continue
            if not stat.S_ISREG(mode):
                raise ValueError('source entry is not a regular file: ' + name)
            raise ValueError('source file absent from Git inventory: ' + name)


def _state(root):
    revision = _git(root, 'rev-parse', '--verify', 'HEAD^{commit}').decode('ascii').strip()
    if not GIT_OBJECT.fullmatch(revision):
        raise ValueError('invalid source base revision')
    top = _path(_git(root, 'rev-parse', '--show-toplevel').decode('utf-8').rstrip('\n'))
    if not root.is_relative_to(top):
        raise ValueError('source root is outside its Git worktree')
    prefix = root.relative_to(top).as_posix()
    prefix = '' if prefix == '.' else _name(prefix)
    reported = _git(root, 'rev-parse', '--show-prefix').decode('utf-8').rstrip('\n').rstrip('/')
    if reported != prefix:
        raise ValueError('ambiguous source root prefix')
    head_raw = _git(root, 'ls-tree', '-r', '-z', 'HEAD', '--', '.')
    index_raw = _git(root, 'ls-files', '--stage', '-z', '--', '.')
    flags_raw = _git(root, 'ls-files', '-v', '-z', '--', '.')
    untracked_raw = _git(root, 'ls-files', '--others', '--exclude-standard', '-z', '--', '.')
    head, index = _tracked(head_raw, index=False), _tracked(index_raw, index=True)
    flags = {}
    for record in _records(flags_raw):
        flag, separator, name = record.partition(' ')
        _name(name)
        if not separator or flag != 'H' or name in flags:
            raise ValueError('hidden/unmerged source index flags: ' + name)
        flags[name] = flag
    if set(flags) != set(index):
        raise ValueError('source index flag inventory drift')
    missing = sorted(set(head) - set(index))
    if missing:
        raise ValueError('deleted/renamed committed source path: ' + missing[0])
    untracked = [_name(name) for name in _records(untracked_raw)]
    if len(untracked) != len(set(untracked)) or set(untracked) & set(index):
        raise ValueError('ambiguous tracked/untracked source inventory')
    names = sorted(set(index) | set(untracked))
    if not names or len(names) > 100000:
        raise ValueError('empty or excessive source inventory')
    core_pin = index.get('core')
    core_stamp = None
    if core_pin and GIT_OBJECT.fullmatch(core_pin):
        # Only the runtime's direct core gitlink is admitted. No nested links,
        # checked-out branch substitutions, hidden files or dirty dependencies.
        core = _path(root / 'core')
        if prefix != 'upstream/runtime' or head.get('core') != core_pin or not (core / '.git').exists():
            raise ValueError('initialize the committed PS2NativeRuntime gitlink')
        if _git(core, 'rev-parse', 'HEAD').decode().strip() != core_pin:
            raise ValueError('PS2NativeRuntime checkout differs from the gitlink')
        if _git(core, 'status', '--porcelain', '--untracked-files=all'):
            raise ValueError('PS2NativeRuntime checkout must be clean')
        tree = _git(core, 'ls-tree', '-r', '-z', 'HEAD')
        members = _tracked(tree, index=False)
        if not members or any(len(mode) != 6 for mode in members.values()):
            raise ValueError('invalid nested runtime source')
        if any(not entry.startswith('H ') for entry in _records(_git(core, 'ls-files', '-v', '-z'))):
            raise ValueError('hidden runtime sources')
        _check_filesystem(root, names, gitlinks={'core'})
        _check_filesystem(core, members)
        names = sorted((set(names) - {'core'}) | {'core/' + name for name in members})
        core_stamp = (core_pin, tree)
    else:
        _check_filesystem(root, names)
    diff_args = ('diff', '--relative', '--binary', '--full-index', '--no-ext-diff',
                 '--no-textconv', '--no-renames', '--no-color', '--src-prefix=a/',
                 '--dst-prefix=b/', '--diff-algorithm=myers', '--no-indent-heuristic',
                 '--unified=3', '--inter-hunk-context=0', 'HEAD', '--', '.')
    diff = _git(root, *diff_args)
    # --name-only trusts stale index stat data. With refresh disabled, ask Git
    # to compare contents; --numstat also retains executable-mode-only changes.
    changed = {_name(record.split('\t', 2)[2]) for record in _records(_git(
        root, 'diff', '--relative', '--numstat', '-z', '--no-ext-diff',
        '--no-textconv', '--no-renames', 'HEAD', '--', '.'))} | set(untracked)
    if not changed.issubset(names):
        raise ValueError('changed source is absent from the scoped inventory')
    # Index entries are retained too: a staged rename/conflict or concurrent add
    # must not disappear merely because the working bytes happen to match HEAD.
    stamp = (revision, prefix, core_stamp, head_raw, index_raw, flags_raw, untracked_raw, diff, frozenset(changed))
    return revision, prefix, names, changed, diff, stamp


def _file(root, name):
    path = _path(root / _name(name))
    if not path.is_relative_to(root):
        raise ValueError('source file is outside the bound root: ' + name)
    try:
        before = path.stat(follow_symlinks=False)
        if not stat.S_ISREG(before.st_mode):
            raise ValueError('source entry is not a regular file: ' + name)
        flags = os.O_RDONLY | getattr(os, 'O_BINARY', 0) | getattr(os, 'O_NOFOLLOW', 0)
        with os.fdopen(os.open(path, flags), 'rb') as stream:
            opened = os.fstat(stream.fileno())
            if (opened.st_dev, opened.st_ino) != (before.st_dev, before.st_ino):
                raise ValueError('source file changed while opening: ' + name)
            digest = hashlib.sha256()
            for block in iter(lambda: stream.read(1 << 20), b''):
                digest.update(block)
            after = os.fstat(stream.fileno())
        _path(path)
        current = path.stat(follow_symlinks=False)
    except OSError as exc:
        raise ValueError('missing/unreadable source file: ' + name) from exc
    signature = lambda s: (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns, s.st_mode)
    # On Windows stat and fstat may report different st_ctime semantics
    # (creation vs. metadata change). Compare each clock with its own API.
    def same_file(a, b):
        if os.name == 'nt':
            return (a.st_dev, a.st_ino, a.st_size, a.st_mtime_ns, a.st_mode) == (
                b.st_dev, b.st_ino, b.st_size, b.st_mtime_ns, b.st_mode)
        return signature(a) == signature(b)

    if (signature(before) != signature(current) or signature(opened) != signature(after)
            or not same_file(before, opened)):
        raise ValueError('source file changed while hashing: ' + name)
    return digest.hexdigest(), signature(current)


def _capture(root):
    root = _path(root)
    if not root.is_dir():
        raise ValueError('source root is not a directory')
    revision, prefix, names, changed, diff, stamp = _state(root)
    observations = {name: _file(root, name) for name in names}
    if _state(root)[-1] != stamp:
        raise ValueError('source tree changed during snapshot')
    # Re-read source bytes as well as Git state: untracked content has no Git
    # diff, and a compiler must not consume a file changed during enumeration.
    if {name: _file(root, name) for name in names} != observations:
        raise ValueError('source content changed during snapshot')
    if _state(root)[-1] != stamp:
        raise ValueError('source tree changed during snapshot')
    files = {name: observations[name][0] for name in names}
    snapshot = {'format': FORMAT, 'base_revision': revision, 'root_prefix': prefix,
                'files': files, 'diff_sha256': hashlib.sha256(diff).hexdigest()}
    return snapshot, {name: files[name] for name in sorted(changed)}


def capture(root):
    """Return a JSON-compatible exact snapshot; never write Git or source files."""
    return _capture(root)[0]


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('duplicate source binding field: ' + key)
        result[key] = value
    return result


def _snapshot(value):
    if isinstance(value, (str, os.PathLike)):
        path = _path(value)
        if not path.is_file() or path.stat().st_size > 16 << 20:
            raise ValueError('source binding is not a bounded regular JSON file')
        try:
            value = json.loads(path.read_bytes(), object_pairs_hook=_unique)
        except (OSError, json.JSONDecodeError, UnicodeDecodeError) as exc:
            raise ValueError('cannot read source binding JSON') from exc
    if not isinstance(value, dict) or set(value) != FIELDS or value.get('format') != FORMAT:
        raise ValueError('invalid source tree binding format/fields')
    if not isinstance(value['base_revision'], str) or not GIT_OBJECT.fullmatch(value['base_revision']):
        raise ValueError('invalid source binding base revision')
    _name(value['root_prefix'], empty=True)
    if not isinstance(value['diff_sha256'], str) or not SHA256.fullmatch(value['diff_sha256']):
        raise ValueError('invalid source binding diff hash')
    files = value['files']
    if not isinstance(files, dict) or not 0 < len(files) <= 100000:
        raise ValueError('invalid source binding file inventory')
    for name, digest in files.items():
        _name(name)
        if not isinstance(digest, str) or not SHA256.fullmatch(digest):
            raise ValueError('invalid source binding file hash: ' + name)
    return {**value, 'files': dict(sorted(files.items()))}


def validate(root, snapshot_or_path):
    """Check exact revision/root/content; distinguish modified from all sources.

    A matching second checkout at the same Git-relative root is valid. Absolute
    machine paths are deliberately not part of this portable source identity.
    """
    expected = _snapshot(snapshot_or_path)
    actual, modified = _capture(root)
    if actual['root_prefix'] != expected['root_prefix']:
        raise ValueError('source root prefix drift')
    if actual['base_revision'] != expected['base_revision']:
        raise ValueError('source revision drift')
    if set(actual['files']) != set(expected['files']):
        raise ValueError('source file inventory drift')
    for name, digest in actual['files'].items():
        if digest != expected['files'][name]:
            raise ValueError('source content drift: ' + name)
    if actual['diff_sha256'] != expected['diff_sha256']:
        raise ValueError('source diff drift')
    return _identity(actual, modified)


def clean_identity(root):
    """Build the same receipt directly from a clean Git tree."""
    actual, modified = _capture(root)
    # Status also detects staged changes cancelled by unstaged edits.
    if modified or _git(root, 'status', '--porcelain', '--untracked-files=all', '--', '.'):
        raise ValueError('runtime source is modified; supply its explicit reviewed --source-binding')
    return _identity(actual, modified)


def _identity(actual, modified):
    canonical = json.dumps(actual, sort_keys=True, ensure_ascii=False,
                           separators=(',', ':')).encode('utf-8')
    return {'revision': actual['base_revision'], 'root_prefix': actual['root_prefix'],
            'modified_files': modified, 'source_files': actual['files'],
            'diff_sha256': actual['diff_sha256'], 'binding_format': FORMAT,
            'manifest_sha256': hashlib.sha256(canonical).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='operation', required=True)
    snapshot = commands.add_parser('snapshot', help='create a new binding outside the source root')
    snapshot.add_argument('--root', type=Path, required=True)
    snapshot.add_argument('--output', type=Path, required=True)
    check = commands.add_parser('check', help='validate without modifying files or Git')
    check.add_argument('--root', type=Path, required=True)
    check.add_argument('--binding', type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.operation == 'snapshot':
            root, output = _path(args.root), _path(args.output)
            if output.is_relative_to(root):
                raise ValueError('snapshot output must be outside the source root')
            binding = capture(root)
            with output.open('x', encoding='utf-8') as stream:
                stream.write(json.dumps(binding, ensure_ascii=False, indent=2) + '\n')
            print(json.dumps({'format': FORMAT, 'files': len(binding['files']),
                              'revision': binding['base_revision'], 'root_prefix': binding['root_prefix']}))
        else:
            identity = validate(args.root, args.binding)
            print(json.dumps({'format': FORMAT, 'files': len(identity['source_files']),
                              'modified_files': len(identity['modified_files']),
                              'revision': identity['revision'], 'root_prefix': identity['root_prefix'],
                              'manifest_sha256': identity['manifest_sha256']}))
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        parser.exit(1, f'source binding rejected: {exc}\n')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
