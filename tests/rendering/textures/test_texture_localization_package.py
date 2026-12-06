"""Controlled localized DDS/export fixtures, no original assets/90-minute claim."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import copy
import hashlib
import json
import struct
import zipfile
import pytest
import test_package_port as ep


@pytest.fixture
def texture_export():
    t=ep.ExportTests();t.setUp();p=ep.port
    try:
        # The production HD modules and all native producers are mandatory;
        # only the localized DDS and its source metadata are invented here.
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
    result=t.call('--texture-localization',str(root))
    assert result['provenance']['texture_localization']['coverage_verified'] is False
    saved=result['provenance']['texture_localization']['files']
    assert set(saved)=={p.TEXTURE_LOCALE_MANIFEST,p.TEXTURE_LOCALE_BANK}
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
    member=p.TEXTURE_LOCALE_BANK
    changes={};mutator=None
    if change=='missing_manifest':changes[p.TEXTURE_LOCALE_MANIFEST]=None
    elif change=='missing_dds':changes[member]=None
    elif change=='tampered_dds':changes[member]=(root/doc['textures'][0]['path']).read_bytes()+b'x'
    elif change=='missing_provenance':mutator=lambda m:m['provenance'].pop('texture_localization')
    else:
        bad=copy.deepcopy(doc);bad['textures'][0]['width']=8193;changes[p.TEXTURE_LOCALE_MANIFEST]=json.dumps(bad).encode()
    target=t.rewrite_archive(changes,mutator)
    with pytest.raises(ValueError,match='texture|localized'):p.verify_archive(target)

@pytest.mark.parametrize('offset,reason',[(16,'directory mismatch'),(-1,'content/receipt drift')])
def test_rehashed_bank_cannot_redirect_or_replace_a_member(texture_export,offset,reason):
    t,root,_=texture_export;p=ep.port
    t.call('--texture-localization',str(root))
    with zipfile.ZipFile(t.destination) as archive:
        bank=bytearray(archive.read(p.TEXTURE_LOCALE_BANK))
    bank[offset]^=1
    def rebind(manifest):
        manifest['provenance']['texture_localization']['files'][p.TEXTURE_LOCALE_BANK]=manifest['files'][p.TEXTURE_LOCALE_BANK]
    rewritten=t.rewrite_archive({p.TEXTURE_LOCALE_BANK:bytes(bank)},rebind)
    with pytest.raises(ValueError,match=reason):p.verify_archive(rewritten)


def test_locale_bank_receipt_checks_the_aggregate_of_verified_members(texture_export):
    t,root,_=texture_export;p=ep.port
    t.call('--texture-localization',str(root))

    def change_receipt(manifest):
        record=manifest['files'][p.TEXTURE_LOCALE_BANK]
        record['sha256']='0'*64
        manifest['provenance']['texture_localization']['files'][p.TEXTURE_LOCALE_BANK]=record

    archive=t.rewrite_archive({},change_receipt)
    with pytest.raises(ValueError,match='archive content hash mismatch'):
        p.verify_archive(archive)


@pytest.mark.parametrize('reader', ['standalone', 'range', 'range_missing_header'])
def test_previous_loose_locale_player_still_verifies(texture_export, reader):
    t,root,doc=texture_export;p=ep.port
    t.call('--texture-localization',str(root))
    row=doc['textures'][0]
    old_name='localization/ru-opening/'+row['path']
    def previous(manifest):
        profile = manifest['provenance']
        if reader != 'range':
            staged = profile['runtime_source']['source_files']
            dds = 'runtime/src/render/gpu/at1_dds_file.hpp'
            del staged[p.ASSET_INPUT]
            if reader == 'standalone':
                staged[dds] = p.LOOSE_DDS_READER_SHA256
            for sources in (profile['native_hd']['source_files'], profile['canonical_native_sources'],
                            profile['project_build_inputs']['launcher_sources']):
                del sources[p.ASSET_INPUT_SOURCE]
                sources['upstream/runtime/' + dds] = staged[dds]
            ep.rebind_archive_runtime(manifest)
        provenance=profile['texture_localization']
        provenance['format']='at1-texture-localization-v1'
        provenance['files']={key:manifest['files'][key] for key in (old_name,p.TEXTURE_LOCALE_MANIFEST)}
    rewritten=t.rewrite_archive({p.TEXTURE_LOCALE_BANK:None,old_name:(root/row['path']).read_bytes()},previous)
    if reader == 'range_missing_header':
        with pytest.raises(ValueError, match='startup archive inventory'):
            p.verify_archive(rewritten)
    else:
        assert p.verify_archive(rewritten)['kind']=='player'
