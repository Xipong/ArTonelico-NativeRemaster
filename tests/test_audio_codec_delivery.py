"""Test the dependency selector with valid source identities, not full archives."""
import json
from pathlib import Path
import sys

import pytest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import package_port as package
from native_package_profile_fixture import runtime_identity


CODEC = 'at1_audio_codec.hpp'
PUBLIC = 'native/' + CODEC
STAGED = 'runtime/include/' + CODEC
CODEC_BYTES = b'// synthetic codec\n'


class Archive:
    def __init__(self,files):self.files=files
    def read(self,name):return self.files[name]


def test_codec_archive_dependency_evidence():
    def roster(kind,evidence=None):
        p = {'runtime_source': runtime_identity({STAGED: CODEC_BYTES} if evidence == 'runtime' else None),
             'canonical_native_sources': {}, 'native_slices': {}}
        m = {'kind': kind, 'provenance': p}
        files = {}
        if evidence=='canonical':p['canonical_native_sources'][PUBLIC]='a'*64
        if evidence=='file':files['upstream/runtime/'+STAGED]=CODEC_BYTES
        if evidence=='source':files['upstream/runtime/runtime/src/at1_native_music.cpp']=b'#include "at1_audio_codec.hpp"\n'
        if evidence=='comment':files['upstream/runtime/runtime/src/at1_native_music.cpp']=b'// #include "at1_audio_codec.hpp"\n'
        if evidence=='hook':p['native_slices']['audio']={'adapter_sources':{PUBLIC:'a'*64}}
        if evidence=='receipt':files['diagnostics/build/'+package.SLICE_RECEIPTS['audio']]=json.dumps({'adapter_sources':{PUBLIC:'a'*64}}).encode()
        return package.archive_slice_native_files(Archive(files),m,set(files))
    for kind in ('source','player'):
        assert CODEC in roster(kind)
        for evidence in ('canonical','runtime','file'):
            assert CODEC in roster(kind,evidence)
    assert CODEC in roster('source','comment')
    assert CODEC in roster('source','source')
    for evidence in ('hook','receipt'):
        assert CODEC in roster('player',evidence)


def test_resource_file_and_audio_codec_dependencies_coexist():
    manifest={'kind':'player','provenance':{
        'runtime_source':runtime_identity(),
        'canonical_native_sources':{PUBLIC:'a'*64, 'native/at1_resource_file.cpp':'b'*64},
        'native_slices':{}}}
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert {CODEC,'at1_resource_file.hpp','at1_resource_file.cpp'}<=roster
    # Metadata removal cannot downgrade either mandatory dependency.
    del manifest['provenance']['canonical_native_sources'][PUBLIC]
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert {CODEC,'at1_resource_file.hpp','at1_resource_file.cpp'}<=roster


def test_codec_archive_dependency_rejects_modified_only_inventory():
    identity = runtime_identity({STAGED: CODEC_BYTES})
    manifest = {'kind': 'source', 'provenance': {'runtime_source': identity}}
    archive = Archive({})
    assert CODEC in package.archive_slice_native_files(archive, manifest, set())

    manifest['provenance']['runtime_source'] = {'modified_files': identity['modified_files']}
    with pytest.raises(ValueError, match='^complete current source-tree inventory required$'):
        package.archive_slice_native_files(archive, manifest, set())
