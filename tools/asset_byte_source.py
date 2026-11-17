"""Owned positional file reads for standalone Linux/WSL asset tooling.

No codec, content authentication, immutable-file claim or gameplay/audio lease.
The caller lends a directory descriptor only while opening the source.
"""
import os
import sys
import threading
from asset_filesystem import parent_fd, regular_at

MAX_FILE_BYTES = 16 << 30
MAX_READ_BYTES = 1 << 20


def _stamp(fd):
    value = os.fstat(fd)
    return (value.st_dev, value.st_ino, value.st_size,
            value.st_mtime_ns, value.st_ctime_ns)


class FileByteSource:
    """Own one no-follow regular-file descriptor until close/context exit.

    Replacement of the pathname does not switch this handle to another file.
    Detected metadata changes or read errors invalidate the handle permanently.
    Metadata comparison is NOT an atomic content snapshot or authentication.
    Reads and close are serialized; no shared seek position is consulted.
    """
    def __init__(self, directory, relative):
        if sys.platform != 'linux' or not callable(getattr(os, 'pread', None)):
            raise ValueError('positional byte source currently requires Linux/WSL')
        self._lock = threading.Lock()
        self._file = regular_at(directory, relative)
        self._invalid = False
        try:
            self._opened = _stamp(self._file.fileno())
            if not 0 <= self._opened[2] <= MAX_FILE_BYTES:
                raise ValueError('byte source exceeds file size bound')
        except BaseException:
            self._file.close()
            raise

    @classmethod
    def open_path(cls, path):
        parent, name = parent_fd(path)
        try:
            return cls(parent, name)
        finally:
            os.close(parent)

    @property
    def size(self):
        """Size observed at open, not a claim about subsequent external writes."""
        return self._opened[2]

    def _check(self):
        if self._file.closed:
            raise ValueError('byte source is closed')
        if self._invalid:
            raise ValueError('byte source is invalidated')
        if _stamp(self._file.fileno()) != self._opened:
            self._invalid = True
            raise ValueError('byte source changed after open')

    def read_at(self, offset, count):
        """Return owned bytes; exact bounded range or error, never partial data."""
        if (type(offset) is not int or type(count) is not int or offset < 0
                or not 0 <= count <= MAX_READ_BYTES or offset > self.size
                or count > self.size - offset):
            raise ValueError('byte source read outside bounds')
        with self._lock:
            try:
                self._check()
                result = bytearray()
                while len(result) < count:
                    part = os.pread(self._file.fileno(), count-len(result), offset+len(result))
                    if not part:
                        raise ValueError('byte source short read')
                    result.extend(part)
                self._check()
                return bytes(result)
            except (OSError, ValueError):
                self._invalid = True
                raise

    def close(self):
        with self._lock:
            self._file.close()

    def __copy__(self):
        raise TypeError('byte source owns its descriptor; copying is not supported')

    def __deepcopy__(self, memo):
        raise TypeError('byte source owns its descriptor; copying is not supported')

    def __enter__(self):
        with self._lock:
            try:
                self._check()
            except BaseException:
                # Failed context entry does not invoke __exit__. Close here
                # without reacquiring the non-recursive ownership lock.
                self._file.close()
                raise
        return self

    def __exit__(self, *_):
        self.close()
