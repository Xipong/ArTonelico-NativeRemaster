"""Differential checks for the retail ADX pair decoder."""
import hashlib

import pytest

from adx_differential import MONO, hooks, leaf, receipt


def test_native_adx_pair_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_pair', MONO)
    assert result['cases']==1323 and result['native_pairs']>1307 and result['preemptions']==30
    result.update(elf_leaf_sha256=hooks.ADX_PAIR_ELF_SHA256,aot_sha256=hooks.ADX_PAIR_AOT_SHA256)
    receipt('native_adx_pair', result)


@pytest.fixture(scope='module')
def audio_archive(request):
    """Verify audio receipts with rehashed ZIP and downstream texture-label bindings."""
    import json
    import zipfile
    from test_package_port import ExportTests, port

    fixture = ExportTests()
    request.addfinalizer(fixture.doCleanups)
    fixture.setUp()
    fixture.call()
    audio_name = port.SLICE_RECEIPTS['audio']
    audio_member = 'diagnostics/build/' + audio_name
    label_member = 'diagnostics/build/' + port.build_helper().TEXTURE_LABEL_RECEIPT
    with zipfile.ZipFile(fixture.destination) as archive:
        original = json.loads(archive.read(audio_member))
        label_bytes = archive.read(label_member)

    def verify(record):
        audio_bytes = json.dumps(record).encode()
        sha = hashlib.sha256(audio_bytes).hexdigest()
        label = json.loads(label_bytes)
        label['input']['files'][audio_name] = label['files'][audio_name] = sha

        def rebind(manifest):
            provenance = manifest['provenance']
            for group in ('native_pipeline', 'native_slices'):
                provenance[group]['audio']['receipt'] = manifest['files'][audio_member]
            provenance['native_pipeline']['texture_label']['receipt'] = manifest['files'][label_member]
            provenance['texture_label_hooks']['receipt'] = manifest['files'][label_member]

        rewritten = fixture.rewrite_archive({audio_member: audio_bytes, label_member: json.dumps(label).encode()}, rebind)
        return port.verify_archive(rewritten)

    assert verify(original)['membership_crc_sha256_verified']
    return original, verify


def test_native_adx_pair_receipt_consumers(audio_archive):
    record, verify = audio_archive
    roster = record['hooks']
    for change in ({'format': 'at1-audio-passive-v1'},
                   {'hooks': dict(list(roster.items())[:-1])},
                   {'hooks': {**roster, 'FFFFFFFF': {}}},
                   {'hooks': list(roster)}):
        with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: audio'):
            verify({**record, **change})


def test_native_adx_receipt_rejects_same_count_address_substitution(audio_archive):
    record, verify = audio_archive
    roster = record['hooks'].copy()
    assert '003BFEBC' not in roster
    roster['003BFEBC'] = roster.pop('003BFEB8')
    with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: audio'):
        verify({**record, 'hooks': roster})
