"""Archived dependency selection only; synthetic bytes, no game/build acceptance."""
import json
import re
import pytest
from test_package_port import port

NAME = 'at1_hse_source_adapter.hpp'
PUBLIC = 'native/' + NAME
STAGED = 'runtime/include/' + NAME
OWNER = 'upstream/runtime/runtime/include/at1_hse_owner_hooks.hpp'
RECEIPT = 'diagnostics/build/' + port.SLICE_RECEIPTS['resource']

class Archive:
    def __init__(self, files): self.files = files
    def read(self, name): return self.files[name]

@pytest.mark.parametrize('kind', ['source', 'player'])
@pytest.mark.parametrize('signal', ['missing', 'canonical', 'runtime', 'member', 'include', 'hook', 'receipt'])
def test_archived_hse_dependency_cannot_drop_a_retained_requirement(monkeypatch, kind, signal):
    canonical, bound, files = {}, {}, {}
    provenance = {'canonical_native_sources': canonical, 'runtime_source': {},
                  'native_slices': {'resource': {'adapter_sources': {}}}}
    manifest = {'kind': kind, 'provenance': provenance}
    monkeypatch.setattr(port, 'verified_source_files', lambda _: bound)
    if signal == 'canonical': canonical[PUBLIC] = 'a'*64
    elif signal == 'runtime': bound[STAGED] = 'a'*64
    elif signal == 'member': files['upstream/runtime/'+STAGED] = b'helper'
    elif signal == 'include': files[OWNER] = ('#include "'+NAME+'"\n').encode()
    elif signal == 'hook': provenance['native_slices']['resource']['adapter_sources'][PUBLIC] = 'a'*64
    elif signal == 'receipt': files[RECEIPT] = json.dumps({'adapter_sources': {PUBLIC: 'a'*64}}).encode()
    selected = port.archive_slice_native_files(Archive(files), manifest, set(files))
    # Omitting or weakening every historic signal still cannot select a partial profile.
    assert NAME in selected
    assert tuple(n for n in selected if n != NAME) == tuple(n for n in port.SLICE_NATIVE_FILES if n != NAME)


def test_current_producer_and_archive_require_helper_with_no_metadata(monkeypatch):
    assert NAME in port.SLICE_NATIVE_FILES
    assert port.build_helper().SLICE_NATIVE_SOURCES[PUBLIC] == STAGED
    monkeypatch.setattr(port, 'verified_source_files', lambda _: {})
    manifest = {'kind': 'source', 'provenance': {'runtime_source': {}, 'canonical_native_sources': {}}}
    files = {PUBLIC: b'current unused project helper', OWNER: b'/* #include "at1_hse_source_adapter.hpp" */\n'}
    assert NAME in port.archive_slice_native_files(Archive(files), manifest, set(files))


def _drop_bound_header(identity):
    identity.get('modified_files', {}).pop(STAGED, None)
    if 'source_files' in identity:
        identity['source_files'].pop(STAGED, None)
        snapshot = {'format': identity['binding_format'], 'base_revision': identity['revision'],
                    'root_prefix': identity['root_prefix'], 'files': identity['source_files'],
                    'diff_sha256': identity['diff_sha256']}
        import hashlib
        identity['manifest_sha256'] = hashlib.sha256(json.dumps(snapshot, sort_keys=True,
            ensure_ascii=False, separators=(',', ':')).encode()).hexdigest()


# Actual transforms and exporter, with the existing explicit synthetic PE/native
# compilation boundary. No original/generated game bytes are checked in.
from test_native_slice_pipeline import export_fixture, composed, export_args, write_zip

@pytest.mark.parametrize('player', [False, True])
def test_current_hse_archive_omission_and_drift(export_fixture, player):
    import zipfile
    test = export_fixture
    payload, manifest = port.prepare(export_args(test, player))
    good = test.root/'hse-current.zip'
    write_zip(good, payload, manifest)
    assert port.verify_archive(good)['kind'] == ('player' if player else 'source')
    for mutation in ('canonical', 'runtime', 'metadata-downgrade', 'content'):
        with zipfile.ZipFile(good) as archive:
            files = {n: archive.read(n) for n in archive.namelist()}
        m = json.loads(files['package-manifest.json'])
        provenance = m['provenance']
        if mutation == 'canonical':
            provenance['canonical_native_sources'][PUBLIC] = '0'*64
        elif mutation == 'runtime':
            _drop_bound_header(provenance['runtime_source'])
        elif mutation == 'metadata-downgrade':
            provenance['canonical_native_sources'].pop(PUBLIC)
            _drop_bound_header(provenance['runtime_source'])
            if not player:
                for name in (PUBLIC, 'upstream/runtime/'+STAGED):
                    del files[name]
                    del m['files'][name]
                assert NAME.encode() in files[OWNER]
            else:
                # Even if the outer producer entry is removed, the byte-bound
                # archived transform still declares the current dependency.
                provenance['native_slices']['resource']['adapter_sources'].pop(PUBLIC)
                assert PUBLIC in json.loads(files[RECEIPT])['adapter_sources']
        elif not player:
            # Rehash outer content too: fail on source byte binding, not ZIP CRC.
            name = 'upstream/runtime/'+STAGED
            files[name] += b'\n// drift\n'
            m['files'][name] = {'size': len(files[name]), 'sha256': port.hashlib.sha256(files[name]).hexdigest()}
        else:
            record = json.loads(files[RECEIPT])
            record['adapter_sources'][PUBLIC] = '0'*64
            files[RECEIPT] = json.dumps(record).encode()
            b = {'size': len(files[RECEIPT]), 'sha256': port.hashlib.sha256(files[RECEIPT]).hexdigest()}
            m['files'][RECEIPT] = b
            provenance['native_slices']['resource']['receipt'] = b
        files['package-manifest.json'] = json.dumps(m).encode()
        bad = test.root/'hse-bad.zip'
        with zipfile.ZipFile(bad, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
            for name, content in files.items(): archive.writestr(name, content)
        reason = 'native (?:slice|source|profile|producer)'
        if not player and mutation == 'runtime':
            reason = '^' + re.escape('archive complete runtime source inventory mismatch: upstream/runtime/' + STAGED) + '$'
        elif not player and mutation == 'content':
            reason = '^archive complete runtime source binding mismatch$'
        with pytest.raises(ValueError, match=reason):
            port.verify_archive(bad)
