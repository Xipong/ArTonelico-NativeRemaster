"""Linux/WSL directory capabilities for standalone asset tooling.

No source identity, format decoding, snapshot policy, resource lifecycle or
streaming lease is supplied here. Returned descriptors/streams belong to caller;
root/parent descriptors accepted by helpers are borrowed.
"""
from contextlib import contextmanager
import ctypes
import errno
import os
from pathlib import Path
import re
import secrets
import shutil
import stat
import sys


_SEGMENT = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,254}\Z')
_DEVICE = re.compile(r'(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\Z')


def portable_name(name):
    return (_SEGMENT.fullmatch(name) and not name.endswith('.')
            and not _DEVICE.fullmatch(name.partition('.')[0].upper()))


def portable_tree(paths, max_parts):
    """Build the expected file tree and reject aliases on case-insensitive hosts."""
    root = {}
    for path in paths:
        parts = path.split('/', max_parts)
        if len(parts) > max_parts or not all(portable_name(part) for part in parts):
            raise ValueError(f'unsafe component path: {path!r}')
        node = root
        for index, part in enumerate(parts):
            key = part.lower()
            leaf = index + 1 == len(parts)
            if key not in node:
                node[key] = (part, None if leaf else {})
            elif leaf or node[key][0] != part or node[key][1] is None:
                raise ValueError(f'duplicate, case-colliding or aliasing component path: {path!r}')
            if not leaf:
                node = node[key][1]
    return root


def file_stamp(info):
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


def directory_fd(path):
    """Linux/WSL directory capability; every component is opened no-follow."""
    if sys.platform != 'linux' or not hasattr(os, 'O_NOFOLLOW') or not hasattr(os, 'O_DIRECTORY'):
        raise ValueError('secure importer currently requires Linux/WSL')
    path=Path(path)
    if '..' in path.parts: raise ValueError('parent traversal refused')
    parts=path.absolute().parts
    fd=os.open(parts[0],os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
    try:
        for part in parts[1:]:
            next_fd=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd)
            os.close(fd);fd=next_fd
        return fd
    except BaseException:
        os.close(fd)
        raise

def parent_fd(path):
    path=Path(path)
    if not path.name or path.name in {'.','..'}: raise ValueError('invalid final name')
    return directory_fd(path.parent),path.name

def regular_at(root, relative):
    path=Path(relative)
    if path.is_absolute() or not path.parts or '..' in path.parts:
        raise ValueError('unsafe relative input path')
    parent=os.dup(root)
    try:
        for part in path.parts[:-1]:
            next_fd=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
            os.close(parent);parent=next_fd
        fd=os.open(path.name,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=parent)
    except OSError as error:
        if error.errno in {errno.ELOOP,errno.ENOTDIR}:
            raise ValueError('symlink/non-directory path refused') from error
        raise
    finally: os.close(parent)
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        os.close(fd);raise ValueError('regular file required')
    return os.fdopen(fd,'rb')

def sync_directory(fd, *, recursive=False):
    """Flush directory entries, children before parents in a private stage.

    Some mounted filesystems do not support directory fsync. File writeback
    remains mandatory; never treat an actual storage error as unsupported.
    """
    if recursive:
        with os.scandir(fd) as entries:
            for entry in entries:
                if entry.is_dir(follow_symlinks=False):
                    child = os.open(entry.name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
                    try:
                        sync_directory(child, recursive=True)
                    finally:
                        os.close(child)
    try:
        os.fsync(fd)
    except OSError as error:
        if error.errno not in (errno.EINVAL, errno.ENOTSUP, errno.EOPNOTSUPP):
            raise


def rename_new(parent, old, new):
    # Same securely opened parent, atomic no-overwrite for files/directories.
    libc=ctypes.CDLL(None,use_errno=True)
    try: rename=libc.renameat2
    except AttributeError as error: raise ValueError('renameat2 required; Linux/WSL only') from error
    rename.argtypes=[ctypes.c_int,ctypes.c_char_p,ctypes.c_int,ctypes.c_char_p,ctypes.c_uint]
    rename.restype=ctypes.c_int
    if rename(parent,os.fsencode(old),parent,os.fsencode(new),1):
        number=ctypes.get_errno()
        raise OSError(number,os.strerror(number),new)

def new_file_at(root, relative):
    """Create an exclusive output stream, opening all parents relative to root."""
    path = Path(relative)
    if path.is_absolute() or not path.parts or '..' in path.parts:
        raise ValueError('unsafe relative output path')
    parent = os.dup(root)
    try:
        for part in path.parts[:-1]:
            try:
                os.mkdir(part, 0o700, dir_fd=parent)
            except FileExistsError:
                pass
            child = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
            os.close(parent)
            parent = child
        fd = os.open(path.name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=parent)
        return os.fdopen(fd, 'wb')
    finally:
        os.close(parent)


@contextmanager
def synced_output(root, name):
    with new_file_at(root, name) as stream:
        yield stream
        stream.flush()
        os.fsync(stream.fileno())


def write_new(root, relative, data):
    with synced_output(root, relative) as stream:
        stream.write(data)


@contextmanager
def staged_directory(parent, name, prefix, *, flat_files=None):
    """Publish a caller-flushed private directory with one no-overwrite rename."""
    try:
        os.stat(name, dir_fd=parent, follow_symlinks=False)
    except FileNotFoundError:
        pass
    else:
        raise FileExistsError(f'output already exists: {name}')
    stage = prefix + secrets.token_hex(16)
    os.mkdir(stage, 0o700, dir_fd=parent)
    fd = os.open(stage, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
    published = False

    def owns(entry):
        try:
            return os.path.samestat(os.fstat(fd), os.stat(entry, dir_fd=parent, follow_symlinks=False))
        except FileNotFoundError:
            return False

    try:
        yield fd
        if not owns(stage):
            raise ValueError('staging directory changed before publication')
        rename_new(parent, stage, name)
        published = True
        if not owns(name):
            raise ValueError('published directory identity changed')
        sync_directory(parent)
    finally:
        try:
            if not published and owns(stage):
                if flat_files is None:
                    shutil.rmtree(stage, dir_fd=parent)
                else:
                    for member in reversed(flat_files):
                        os.unlink(member, dir_fd=fd)
                    os.rmdir(stage, dir_fd=parent)
        finally:
            os.close(fd)
