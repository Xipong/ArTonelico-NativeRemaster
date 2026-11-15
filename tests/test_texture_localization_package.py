"""Controlled localized DDS/export fixtures, no original assets/90-minute claim."""
import copy
import hashlib
import json
from pathlib import Path
import struct
import pytest
import test_package_port as ep


@pytest.fixture
def texture_export():
    t=ep.ExportTests();t.setUp();p=ep.port
    try:
        # Entire HD adapter is invented here: no snapshot of the changing lane.
        for public,staged in p.HD_NATIVE_SOURCES.items():
            data=b'// controlled native HD fixture\n'
            if public.endswith('xxhash.h'):data=b'/* xxHash BSD 2-Clause License Copyright fixture AS IS */\n'
            ep.put(t.project,public,data);ep.put(t.runtime,staged,data)
        ep.put(t.project,p.HD_SAMPLING_SOURCE,b'// controlled sampler\n')
        ep.put(t.runtime,'runtime/src/gs/gpu/gs.wgsl',b'// controlled sampler\n')
        ep.put(t.runtime,'CMakeLists.txt','add_library(runtime runtime/src/gs/gpu/at1_hd_textures.cpp)\n')
        t.native_receipt['native_hd']=t.hd_stamp()
        t.native_receipt['canonical_native_sources']=t.hd_stamp()['source_files']
        t.native_receipt['elf_sha256']=p.RESOURCE_ELF_SHA;t.rebind_runtime_receipt()
        t.launcher_receipt['accepted_elf_sha256']=p.RESOURCE_ELF_SHA;ep.json_put(t.lb,'launcher-build.json',t.launcher_receipt)
        root=t.root/'localized input';key='1234-00000000'
        data=bytearray(136);data[:4]=b'DDS ';struct.pack_into('<I',data,4,124);struct.pack_into('<II',data,12,4,4)
        struct.pack_into('<I',data,76,32);data[84:88]=b'DXT1'
        ep.put(root,'textures/'+key+'.dds',data)
        doc={'format':'at1-texture-localization-v1','locale':'ru','elf_sha256':p.RESOURCE_ELF_SHA,'textures':[
            {'key':key,'path':'textures/'+key+'.dds','size':len(data),'sha256':hashlib.sha256(data).hexdigest(),
             'width':4,'height':4,'source_width':4,'source_height':4,
             'source':{'root_ordinal':8,'root_name':'menu/menu.fp','member_ordinal':2,'member_name':'menu/title.tm2.lzr',
                       'extent_sha256':'a'*64,'root_sector':128,'member_offset':64,'member_size':136},
             'text_regions':[{'ja':'始める','ru':'Начать','rect':[0,0,4,4]}]}]}
        ep.json_put(root,'texture-localization.json',doc)
        yield t,root,doc
    finally:t.doCleanups()


def test_real_optional_export_inventory_and_source_exclusion(texture_export):
    t,root,_=texture_export;p=ep.port
    result=t.call('--texture-localization',str(root),'--renderer','native')
    assert result['provenance']['texture_localization']['coverage_verified'] is False
    assert p.verify_archive(t.destination)['kind']=='player'
    t.destination=t.root/'source.zip'
    source=t.call(source=True)
    assert 'texture_localization' not in source['provenance']
    t.destination=t.root/'refused.zip'
    response=t.call('--texture-localization',str(root),source=True,success=False)
    assert 'PLAYER-only' in response['error']


@pytest.mark.parametrize('change', ['empty','wrong_elf','uppercase','leading_zero','tcc_alias','traversal','bool_size',
    'negative_dimension','oversized_dimension','bad_sha','empty_ru','bad_rect','bad_source','duplicate'])
def test_manifest_refuses_one_leaf_mutants(texture_export,change):
    t,root,doc=texture_export;p=ep.port
    bad=copy.deepcopy(doc);row=bad['textures'][0]
    if change=='empty':bad['textures']=[]
    elif change=='wrong_elf':bad['elf_sha256']='0'*64
    elif change=='uppercase':row['key']='ABCD-00000000'
    elif change=='leading_zero':row['key']='01234-00000000'
    elif change=='tcc_alias':row['key']='1234-00004000'
    elif change=='traversal':row['path']='textures/../1234-00000000.dds'
    elif change=='bool_size':row['size']=True
    elif change=='negative_dimension':row['height']=-1
    elif change=='oversized_dimension':row['width']=8193
    elif change=='bad_sha':row['sha256']='xyz'
    elif change=='empty_ru':row['text_regions'][0]['ru']=' '
    elif change=='bad_rect':row['text_regions'][0]['rect']=[0,0,5,4]
    elif change=='bad_source':row['source']['extent_sha256']='x'*64
    else:bad['textures'].append(copy.deepcopy(row))
    with pytest.raises(ValueError):p.texture_locale_manifest(json.dumps(bad).encode())


@pytest.mark.parametrize('change',['missing','tampered','extra','symlink'])
def test_prepare_refuses_dds_payload_drift(texture_export,change):
    t,root,doc=texture_export
    path=root/doc['textures'][0]['path']
    if change=='missing':path.unlink()
    elif change=='tampered':path.write_bytes(path.read_bytes()+b'!')
    elif change=='extra':ep.put(root,'textures/alias.dds',b'extra')
    else:
        original=root/'original.dds';path.rename(original);path.symlink_to(original)
    response=t.call('--texture-localization',str(root),success=False)
    if change=='tampered':
        assert 'localized texture content/receipt drift' in response['error']
    else:
        assert any(s in response['error'] for s in ('missing','mismatch','symlink'))


@pytest.mark.parametrize('change',['missing_manifest','missing_dds','tampered_dds','missing_provenance','manifest_rehash'])
def test_archive_refuses_missing_tampered_localization(texture_export,change):
    t,root,doc=texture_export;p=ep.port
    t.call('--texture-localization',str(root))
    member='localization/ru-opening/'+doc['textures'][0]['path']
    changes={};mutator=None
    if change=='missing_manifest':changes[p.TEXTURE_LOCALE_MANIFEST]=None
    elif change=='missing_dds':changes[member]=None
    elif change=='tampered_dds':changes[member]=(root/doc['textures'][0]['path']).read_bytes()+b'x'
    elif change=='missing_provenance':mutator=lambda m:m['provenance'].pop('texture_localization')
    else:
        bad=copy.deepcopy(doc);bad['textures'][0]['width']=8193;changes[p.TEXTURE_LOCALE_MANIFEST]=json.dumps(bad).encode()
    target=t.rewrite_archive(changes,mutator)
    with pytest.raises(ValueError,match='texture|localized'):p.verify_archive(target)
