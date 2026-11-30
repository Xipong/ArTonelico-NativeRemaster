"""Synthetic byte-source capability/lifetime checks, no private game data."""
import os
from pathlib import Path
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools'))
import asset_byte_source as source
from asset_filesystem import directory_fd

pytestmark = pytest.mark.skipif(sys.platform != 'linux', reason='Linux/WSL opener only; Windows not implemented')

@pytest.fixture
def owned(tmp_path):
    payload=bytes(range(256))*32
    (tmp_path/'asset.bin').write_bytes(payload)
    root=directory_fd(tmp_path)
    try:
        with source.FileByteSource(root,'asset.bin') as handle:
            yield handle,payload,tmp_path
    finally:
        os.close(root)


def test_range_parity_empty_boundary_and_owned_result(owned):
    handle,payload,_=owned
    assert handle.size==len(payload)
    for start,count in ((0,0),(len(payload),0),(0,257),(128,1024),(len(payload)-1,1)):
        assert handle.read_at(start,count)==payload[start:start+count]
    captured=handle.read_at(0,12)
    handle.close()
    assert captured==payload[:12]
    with pytest.raises(ValueError,match='closed'):handle.read_at(0,0)
    handle.close()


@pytest.mark.parametrize('offset,count', [(-1,1),(0,-1),(True,1),(0,False),(0,1.0),(8192,1),
                                        (8193,0),(0,source.MAX_READ_BYTES+1)])
def test_rejects_ranges_before_io(owned,monkeypatch,offset,count):
    handle,_,_=owned
    monkeypatch.setattr(source.os,'pread',lambda *a:pytest.fail('invalid range performed IO'))
    with pytest.raises(ValueError,match='bounds'):handle.read_at(offset,count)


def test_root_can_close_and_path_replacement_does_not_reopen(tmp_path):
    (tmp_path/'asset').write_bytes(b'original')
    root=directory_fd(tmp_path)
    handle=source.FileByteSource(root,'asset')
    os.close(root)
    try:
        (tmp_path/'asset').rename(tmp_path/'previous')
        (tmp_path/'asset').write_bytes(b'replaced')
        # Rename may change ctime, so this conservative handle may invalidate.
        # It must never return replacement bytes from the reopened pathname.
        try: assert handle.read_at(0,8)==b'original'
        except ValueError as error: assert 'changed' in str(error)
    finally:handle.close()


def test_changed_inode_bytes_invalidate_permanently(owned):
    handle,_,path=owned
    (path/'asset.bin').write_bytes(b'changed')
    with pytest.raises(ValueError,match='changed'):handle.read_at(0,1)
    with pytest.raises(ValueError,match='invalidated'):handle.read_at(0,1)


def test_short_reads_are_completed_without_seek(owned,monkeypatch):
    handle,payload,_=owned
    real=source.os.pread
    monkeypatch.setattr(source.os,'pread',lambda fd,n,at:real(fd,min(n,7),at))
    assert handle.read_at(9,100)==payload[9:109]


def test_unexpected_eof_and_io_error_do_not_return_partial_data(owned,monkeypatch):
    handle,_,_=owned
    monkeypatch.setattr(source.os,'pread',lambda *a:b'')
    with pytest.raises(ValueError,match='short read'):handle.read_at(0,2)
    with pytest.raises(ValueError,match='invalidated'):handle.read_at(0,2)


def test_mutation_during_read_is_not_returned(owned,monkeypatch):
    handle,_,path=owned
    real=source.os.pread
    def changed(fd,n,at):
        data=real(fd,n,at)
        (path/'asset.bin').write_bytes(b'new')
        return data
    monkeypatch.setattr(source.os,'pread',changed)
    with pytest.raises(ValueError,match='changed'):handle.read_at(0,2)


def test_close_waits_for_active_read(owned,monkeypatch):
    handle,payload,_=owned
    entered=threading.Event(); release=threading.Event(); close_started=threading.Event()
    real=source.os.pread
    def blocked(fd,n,at):
        entered.set()
        assert release.wait(5)
        return real(fd,n,at)
    def close():
        close_started.set();handle.close()
    monkeypatch.setattr(source.os,'pread',blocked)
    with ThreadPoolExecutor(max_workers=2) as pool:
        reading=pool.submit(handle.read_at,0,10)
        assert entered.wait(5)
        closing=pool.submit(close)
        assert close_started.wait(5)
        assert not closing.done()
        release.set()
        assert reading.result(timeout=5)==payload[:10]
        closing.result(timeout=5)
    with pytest.raises(ValueError,match='closed'):handle.read_at(0,1)


@pytest.mark.parametrize('relative', ['../outside','link','folder/link'])
def test_no_follow_or_traversal(tmp_path,relative):
    (tmp_path/'real').write_bytes(b'x');(tmp_path/'folder').mkdir()
    (tmp_path/'link').symlink_to(tmp_path/'real')
    (tmp_path/'folder/link').symlink_to(tmp_path/'real')
    root=directory_fd(tmp_path)
    try:
        with pytest.raises(ValueError):source.FileByteSource(root,relative)
    finally:os.close(root)


def test_io_error_invalidates(owned,monkeypatch):
    handle,_,_=owned
    def failure(*a):raise OSError('controlled read error')
    monkeypatch.setattr(source.os,'pread',failure)
    with pytest.raises(OSError,match='controlled'):handle.read_at(0,1)
    with pytest.raises(ValueError,match='invalidated'):handle.read_at(0,1)


def test_file_size_admission_closes_rejected_descriptor(tmp_path,monkeypatch):
    # A sparse file exercises the real size admission without allocating 16 GiB.
    with (tmp_path/'asset').open('wb') as stream:
        stream.truncate(source.MAX_FILE_BYTES+1)
    opened=[]
    original=source.regular_at
    def tracked(*args):
        stream=original(*args);opened.append(stream);return stream
    monkeypatch.setattr(source,'regular_at',tracked)
    root=directory_fd(tmp_path)
    try:
        with pytest.raises(ValueError,match='file size bound'):source.FileByteSource(root,'asset')
    finally:os.close(root)
    assert opened and all(stream.closed for stream in opened)


def test_copy_attempt_cannot_invalidate_the_original_owner(owned):
    import copy
    handle,payload,_=owned
    for copier in (copy.copy,copy.deepcopy):
        try:
            duplicate=copier(handle)
        except TypeError:
            pass
        else:
            try:
                assert duplicate.read_at(0,2)==payload[:2]
            finally:
                duplicate.close()
        assert handle.read_at(0,2)==payload[:2]
    assert handle.read_at(0,2)==payload[:2]


@pytest.mark.parametrize('failure', ['metadata', 'stat-error'])
def test_failed_context_entry_closes_retained_handle(tmp_path,monkeypatch,failure):
    path=tmp_path/'asset';path.write_bytes(b'original')
    opened=[]
    original=source.regular_at
    def tracked(*args):
        stream=original(*args);opened.append(stream);return stream
    monkeypatch.setattr(source,'regular_at',tracked)
    handle=source.FileByteSource.open_path(path)
    if failure=='metadata':
        path.write_bytes(b'changed contents')
        expected=ValueError
    else:
        descriptors={stream.fileno() for stream in opened}
        real_fstat=os.fstat
        def broken_stat(fd):
            if fd in descriptors:raise OSError('controlled fstat failure')
            return real_fstat(fd)
        monkeypatch.setattr(os,'fstat',broken_stat)
        expected=OSError
    with pytest.raises(expected):
        with handle:
            pytest.fail('failed entry must not run the context body')
    # The object remains referenced: closure must not depend on garbage collection.
    assert opened and all(stream.closed for stream in opened)
    with pytest.raises(ValueError,match='closed'):handle.read_at(0,1)
    handle.close()
