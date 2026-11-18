"""Required codec/resource closure cannot be downgraded by missing metadata.

The selector is tested independently; partial records are not valid archives.
"""
import json
from pathlib import Path
import sys
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import package_port as package

class Archive:
    def __init__(self,files):self.files=files
    def read(self,name):return self.files[name]

def test_codec_archive_dependency_evidence():
    public='native/at1_audio_codec.hpp';staged='runtime/include/at1_audio_codec.hpp'
    def roster(kind,evidence=None):
        m={'kind':kind,'provenance':{'runtime_source':{'modified_files':{}},'canonical_native_sources':{},'native_slices':{}}};p=m['provenance'];files={}
        if evidence=='canonical':p['canonical_native_sources'][public]='a'*64
        if evidence=='runtime':p['runtime_source']['modified_files'][staged]='a'*64
        if evidence=='file':files['upstream/runtime/'+staged]=b'//codec'
        if evidence=='source':files['upstream/runtime/runtime/src/at1_native_music.cpp']=b'#include "at1_audio_codec.hpp"\n'
        if evidence=='comment':files['upstream/runtime/runtime/src/at1_native_music.cpp']=b'// #include "at1_audio_codec.hpp"\n'
        if evidence=='hook':p['native_slices']['audio']={'adapter_sources':{public:'a'*64}}
        if evidence=='receipt':files['diagnostics/build/'+package.SLICE_RECEIPTS['audio']]=json.dumps({'adapter_sources':{public:'a'*64}}).encode()
        return package.archive_slice_native_files(Archive(files),m,set(files))
    for kind in ('source','player'):
        assert 'at1_audio_codec.hpp' in roster(kind)
        for evidence in ('canonical','runtime','file'):
            assert 'at1_audio_codec.hpp' in roster(kind,evidence)
    assert 'at1_audio_codec.hpp' in roster('source','comment')
    assert 'at1_audio_codec.hpp' in roster('source','source')
    for evidence in ('hook','receipt'):
        assert 'at1_audio_codec.hpp' in roster('player',evidence)

def test_resource_file_and_audio_codec_dependencies_coexist():
    manifest={'kind':'player','provenance':{
        'runtime_source':{'modified_files':{}},
        'canonical_native_sources':{
            'native/at1_audio_codec.hpp':'a'*64,
            'native/at1_resource_file.cpp':'b'*64},
        'native_slices':{}}}
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert {'at1_audio_codec.hpp','at1_resource_file.hpp','at1_resource_file.cpp'}<=roster
    # Metadata removal cannot downgrade either mandatory dependency.
    del manifest['provenance']['canonical_native_sources']['native/at1_audio_codec.hpp']
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert 'at1_audio_codec.hpp' in roster
    assert {'at1_resource_file.hpp','at1_resource_file.cpp'}<=roster
