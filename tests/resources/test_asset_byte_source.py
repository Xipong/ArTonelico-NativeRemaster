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
