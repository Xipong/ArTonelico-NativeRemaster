"""Execute actual producer and ZIP dependency gate on synthetic game-data."""
import copy
import json
from pathlib import Path
import zipfile
import pytest
from test_game_data import retail_fixture, make_payload, gd
from test_pak_boundary import tool, TOOLS


def test_actual_producer_binds_sibling_and_zip_verifier_requires_it(retail_fixture, tmp_path):
    source, elf = retail_fixture
    payload_root = make_payload(tmp_path,source,elf)
    project=tmp_path/'project';(project/'tools').mkdir(parents=True)
    # Only the retail identities are replaced for this synthetic fixture; all
    # validator/importer code, including shared-reader loading, remains actual.
    text=(TOOLS/'build_game_data.py').read_text()
    import re
    for name,value in [('ISO_BYTES',gd.ISO_BYTES),('ISO_SHA256',gd.ISO_SHA256),('ELF_SHA256',gd.ELF_SHA256)]:
        text=re.sub(r'^'+name+r' = .*$',name+' = '+repr(value),text,flags=re.M)
    (project/'tools/build_game_data.py').write_text(text)
    helper=project/'tools/at1_pak.py';helper.write_bytes((TOOLS/'at1_pak.py').read_bytes())
    p=tool('package_port');payload=p.Payload();provenance={}
    p.add_game_data(payload,provenance,payload_root,project,gd.ELF_SHA256)
    record=provenance['game_data']
    assert record['format']=='at1-native-game-data-v2'
    assert record['producer_reader']==p.binding(helper)
    assert record['producer_script']==p.binding(project/'tools/build_game_data.py')
    helper.unlink()
    with pytest.raises(ValueError,match='at1_pak'):
        p.add_game_data(p.Payload(),{},payload_root,project,gd.ELF_SHA256)
    helper.write_bytes((TOOLS/'at1_pak.py').read_bytes())
    # A real verifier call reaches the game-data dependency gate. Remaining
    # player payload is intentionally absent; this is not a complete player ZIP.
    payload.add('config/launcher-defaults.ini',b'[launcher]\nrenderer=native\n')
    def verify(candidate):
        manifest={'format':'artonelico-port-package-v1','kind':'player','native_only':True,
                  'files':payload.inventory,'provenance':{'runtime_source':{'modified_files':{}},
                  'accepted_elf_sha256':gd.ELF_SHA256,'game_data':candidate}}
        archive=tmp_path/'case.zip'
        with zipfile.ZipFile(archive,'w') as out:
            for name,value in payload.files.items():
                out.writestr(name,value.read_bytes() if isinstance(value,Path) else value)
            out.writestr('package-manifest.json',json.dumps(manifest))
        p.verify_archive(archive)
    for bad in (None,{}, {'size':1,'sha256':'bad'}):
        candidate=copy.deepcopy(record);candidate['producer_reader']=bad
        with pytest.raises(ValueError,match='producer_reader'):
            verify(candidate)
