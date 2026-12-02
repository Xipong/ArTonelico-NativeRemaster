"""Linux/WSL directory capabilities for standalone asset tooling.

No source identity, format decoding, snapshot policy, resource lifecycle or
streaming lease is supplied here. Returned descriptors/streams belong to caller;
root/parent descriptors accepted by helpers are borrowed. No destructive cleanup.
"""
import ctypes
import errno
import os
from pathlib import Path
import stat
import sys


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

def write_new(root, relative, data):
    """Create only inside a borrowed directory capability; never follow links."""
    path=Path(relative)
    if path.is_absolute() or not path.parts or any(p in {'.','..'} for p in path.parts):
        raise ValueError('unsafe relative output path')
    parts=path.parts
    fd=os.dup(root)
    try:
        for part in parts[:-1]:
            try: os.mkdir(part,0o700,dir_fd=fd)
            except FileExistsError: pass
            next_fd=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd)
            os.close(fd);fd=next_fd
        out=os.open(parts[-1],os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600,dir_fd=fd)
        with os.fdopen(out,'wb') as stream:
            stream.write(data);stream.flush();os.fsync(stream.fileno())
    finally: os.close(fd)
