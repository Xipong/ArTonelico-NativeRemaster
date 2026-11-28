"""Current HSE source and transform archive rejection checks."""
import json
import re
import pytest
from test_package_port import port

NAME = 'at1_hse_source_adapter.hpp'
PUBLIC = 'native/' + NAME
STAGED = 'runtime/include/' + NAME
OWNER = 'upstream/runtime/runtime/include/at1_hse_owner_hooks.hpp'
RECEIPT = 'diagnostics/build/' + port.SLICE_RECEIPTS['resource']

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
