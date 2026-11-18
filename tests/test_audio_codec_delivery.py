import json
from pathlib import Path
import sys
import pytest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import package_port as package
import verify_ru_source_build as verify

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
        assert 'at1_audio_codec.hpp' not in roster(kind)
        for evidence in ('canonical','runtime','file'):
            assert 'at1_audio_codec.hpp' in roster(kind,evidence)
    assert 'at1_audio_codec.hpp' not in roster('source','comment')
    assert 'at1_audio_codec.hpp' in roster('source','source')
    for evidence in ('hook','receipt'):
        assert 'at1_audio_codec.hpp' in roster('player',evidence)

def test_source_reconstruction_requires_codec_only_for_split(tmp_path):
    files=[f'runtime/{sub}/{stem}{ext}' for stem in ('at1_native_resources','at1_native_lzr','at1_native_music') for sub,ext in (('include','.hpp'),('src','.cpp'))]
    files += ['runtime/include/'+n for n in ('at1_audio_contract.hpp','at1_audio_trace.hpp','at1_audio_loop_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc','at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc')]
    for name in files:
        f=tmp_path/name;f.parent.mkdir(parents=True,exist_ok=True);f.write_text('// historical self-contained module\n')
    assert 'audio' in verify.stages_for(tmp_path)
    (tmp_path/'runtime/src/at1_native_music.cpp').write_text('#include "at1_audio_codec.hpp"\n')
    with pytest.raises(ValueError,match='partial or symlink native slices'):verify.stages_for(tmp_path)
    (tmp_path/'runtime/include/at1_audio_codec.hpp').write_text('//codec\n')
    assert 'audio' in verify.stages_for(tmp_path)

def test_resource_file_and_audio_codec_dependencies_coexist():
    manifest={'kind':'player','provenance':{
        'runtime_source':{'modified_files':{}},
        'canonical_native_sources':{
            'native/at1_audio_codec.hpp':'a'*64,
            'native/at1_resource_file.cpp':'b'*64},
        'native_slices':{}}}
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert {'at1_audio_codec.hpp','at1_resource_file.hpp','at1_resource_file.cpp'}<=roster
    # Dropping one feature's evidence does not drop the other feature's closure.
    del manifest['provenance']['canonical_native_sources']['native/at1_audio_codec.hpp']
    roster=set(package.archive_slice_native_files(Archive({}),manifest,set()))
    assert 'at1_audio_codec.hpp' not in roster
    assert {'at1_resource_file.hpp','at1_resource_file.cpp'}<=roster
