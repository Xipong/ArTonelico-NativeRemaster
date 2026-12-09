"""Differential checks for the retail ADX pair decoder."""
import pytest

from adx_differential import MONO, hooks, leaf, receipt


def test_native_adx_pair_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_pair', MONO)
    assert result['cases']==1323 and result['native_pairs']>1307 and result['preemptions']==30
    result.update(elf_leaf_sha256=hooks.ADX_PAIR_ELF_SHA256,aot_sha256=hooks.ADX_PAIR_AOT_SHA256)
    receipt('native_adx_pair', result)


@pytest.fixture(scope='module')
def audio_archive(request):
    """Verify audio semantics after rehashing the complete compilation and ZIP."""
    import json
    import zipfile
    from test_package_port import ExportTests, port

    fixture = ExportTests()
    request.addfinalizer(fixture.doCleanups)
    fixture.setUp()
    fixture.call()
    member = 'diagnostics/build/' + port.COMPILATION_RECEIPT
    with zipfile.ZipFile(fixture.destination) as archive:
        compilation_bytes = archive.read(member)
    original = json.loads(compilation_bytes)['stages']['audio']

    def verify(record):
        compilation = json.loads(compilation_bytes)
        compilation['stages']['audio'] = record
        def rebind(manifest):
            manifest['provenance']['native_compilation'] = manifest['files'][member]
        rewritten = fixture.rewrite_archive({member: json.dumps(compilation).encode()}, rebind)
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
