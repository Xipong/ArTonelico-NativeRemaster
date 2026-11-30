"""Actual importer integration with synthetic identity/LZR source fixtures."""
import json
import os
from pathlib import Path
import sys
from unittest.mock import patch

import pytest
import test_asset_directory as directory_tests
import asset_byte_source as byte_source

m, digest = directory_tests.m, directory_tests.digest


@pytest.fixture
def case():
    test=directory_tests.WorkspaceTests();test.setUp()
    try:yield test
    finally:test.doCleanups()


def test_actual_export_keeps_exact_manifest_and_source_bytes(case,monkeypatch):
    reads=[];owners=[]
    real=byte_source.FileByteSource.read_at
    def observed(self,offset,count):
        owners.append(self);reads.append((offset,count))
        assert count<=byte_source.MAX_READ_BYTES
        return real(self,offset,count)
    monkeypatch.setattr(byte_source.FileByteSource,'read_at',observed)
    result=case.export()
    expected=dict(format=m.FORMAT, source_size=len(case.original),source_sha256=digest(case.original),
                  source_binding=case.document['source_binding'],assets=[m.source_row(row) for row in case.rows])
    assert result==expected
    assert json.loads((case.work/'workspace.json').read_text()) == expected
    assert reads and all(0 <= offset <= len(case.original) - count for offset, count in reads)
    for owner in tuple(owners):
        with pytest.raises(ValueError, match='closed'):
            owner.read_at(0, 1)
    assert case.source.read_bytes()==case.original
    for row in result['assets']:
        assert (case.work/row['file']).read_bytes()==case.original[row['offset']:row['offset']+row['size']]


def test_import_refuses_mutation_between_digest_and_selected_read(case,monkeypatch):
    real=m.digest_byte_source
    handles=[]
    def changed(source):
        handles.append(source)
        result=real(source)
        case.source.write_bytes(b'changed after digest')
        return result
    monkeypatch.setattr(m,'digest_byte_source',changed)
    with pytest.raises(ValueError,match='changed'):case.export()
    assert not case.work.exists()
    assert not any(path.name=='workspace.json' for path in case.root.rglob('*'))
    with pytest.raises(ValueError,match='closed'):handles[0].read_at(0,1)


def test_source_path_replacement_never_imports_the_replacement(case,monkeypatch):
    real=m.digest_byte_source
    def replaced(source):
        result=real(source)
        case.source.rename(case.root/'original-inode')
        case.source.write_bytes(b'foreign replacement')
        return result
    monkeypatch.setattr(m,'digest_byte_source',replaced)
    try:
        result=case.export()
    except ValueError as error:
        assert 'changed' in str(error)
        assert not case.work.exists()
    else:
        for row in result['assets']:
            assert (case.work/row['file']).read_bytes()==case.original[row['offset']:row['offset']+row['size']]
    assert case.source.read_bytes()==b'foreign replacement'


def test_large_extent_and_digest_are_bounded_without_seek(tmp_path):
    payload=b'abcd'*(600<<10)
    path=tmp_path/'source';path.write_bytes(payload)
    with byte_source.FileByteSource.open_path(path) as source:
        size,sha=m.digest_byte_source(source)
        assert (size,sha)==(len(payload),digest(payload))
        assert m.read_asset_extent(source,7,len(payload)-19)==payload[7:-12]


def test_windows_refusal_is_explicit_before_import_writes(case,monkeypatch):
    before={p.relative_to(case.root):p.read_bytes() for p in case.root.rglob('*') if p.is_file()}
    monkeypatch.setattr(sys,'platform','win32')
    with pytest.raises(ValueError,match='Linux/WSL'):case.export()
    assert not case.work.exists()
    assert not list(case.root.glob('.at1-import-*'))
    assert {p.relative_to(case.root):p.read_bytes() for p in case.root.rglob('*') if p.is_file()}==before


def test_direct_constructor_windows_refuses_before_open(monkeypatch):
    monkeypatch.setattr(sys,'platform','win32')
    monkeypatch.setattr(byte_source,'regular_at',lambda *args:pytest.fail('unexpected file IO'))
    with pytest.raises(ValueError,match='Linux/WSL'):byte_source.FileByteSource(123,'asset')
