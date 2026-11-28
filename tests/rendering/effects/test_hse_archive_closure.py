"""Current HSE source and transform archive rejection checks."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import json
import pytest
from test_package_port import port, rebind_archive_runtime

NAME = 'at1_hse_source_adapter.hpp'
PUBLIC = 'native/' + NAME
STAGED = 'runtime/include/' + NAME
OWNER = 'native/at1_hse_owner_hooks.hpp'
RECEIPT = 'diagnostics/build/' + port.SLICE_RECEIPTS['resource']

# Actual transforms and exporter, with the existing explicit synthetic PE/native
# compilation boundary. No original/generated game bytes are checked in.
from test_native_slice_pipeline import composed, export_args, export_baseline, export_fixture, write_zip

@pytest.mark.parametrize('player', [False, True])
def test_current_hse_archive_omission_and_drift(export_fixture, player):
    import zipfile
    test = export_fixture
    payload, manifest = port.prepare(export_args(test, player))
    good = test.root/'hse-current.zip'
    write_zip(good, payload, manifest)
    assert port.verify_archive(good)['kind'] == ('player' if player else 'source')
    for mutation in ('canonical', 'restored-mirror', 'metadata-downgrade', 'content'):
        with zipfile.ZipFile(good) as archive:
            files = {n: archive.read(n) for n in archive.namelist()}
        m = json.loads(files['package-manifest.json'])
        provenance = m['provenance']
        if mutation == 'canonical':
            provenance['canonical_native_sources'][PUBLIC] = '0'*64
        elif mutation == 'restored-mirror':
            # Reinsert the retired copy with an honest source identity, not a bad ZIP hash.
            digest = provenance['canonical_native_sources'][PUBLIC]
            identity = provenance['runtime_source']
            identity['source_files'][STAGED] = digest
            identity['modified_files'][STAGED] = digest
            rebind_archive_runtime(m)
            if not player:
                member = 'upstream/runtime/' + STAGED
                files[member] = files[PUBLIC]
                m['files'][member] = dict(m['files'][PUBLIC])
        elif mutation == 'metadata-downgrade':
            provenance['canonical_native_sources'].pop(PUBLIC)
            if not player:
                del files[PUBLIC]
                del m['files'][PUBLIC]
                assert NAME.encode() in files[OWNER]
            else:
                # Even if the outer producer entry is removed, the byte-bound
                # archived transform still declares the current dependency.
                provenance['native_slices']['resource']['adapter_sources'].pop(PUBLIC)
                assert PUBLIC in json.loads(files[RECEIPT])['adapter_sources']
        elif not player:
            # Rehash outer content too: fail on source byte binding, not ZIP CRC.
            name = PUBLIC
            files[name] += b'\n// drift\n'
            m['files'][name] = {'size': len(files[name]), 'sha256': port.hashlib.sha256(files[name]).hexdigest()}
        else:
            record = json.loads(files[RECEIPT])
            record['adapter_sources'][PUBLIC] = '0'*64
            files[RECEIPT] = json.dumps(record).encode()
            b = {'size': len(files[RECEIPT]), 'sha256': port.hashlib.sha256(files[RECEIPT]).hexdigest()}
            m['files'][RECEIPT] = b
            provenance['native_slices']['resource']['receipt'] = b
            provenance['native_pipeline']['resource']['receipt'] = b
        files['package-manifest.json'] = json.dumps(m).encode()
        bad = test.root/'hse-bad.zip'
        with zipfile.ZipFile(bad, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
            for name, content in files.items(): archive.writestr(name, content)
        reason = 'native (?:slice|source|profile|producer)|archive direct native source binding mismatch|archive complete native source inventory mismatch'
        if mutation == 'restored-mirror' or (not player and mutation in ('canonical', 'content')):
            reason = '^archive direct native source binding mismatch: ' + PUBLIC + '$'
        elif mutation == 'metadata-downgrade':
            reason = '^archive complete native source inventory mismatch$'
        with pytest.raises(ValueError, match=reason):
            port.verify_archive(bad)
