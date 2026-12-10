"""Verify complete exported PLAYER receipts and reject tampered source actions.

No AST fragments, copied verifier predicates or implementation rosters are used:
these tests exercise the public archive verifier on the exporter's real output.
"""
from __future__ import annotations

import copy
import hashlib
import json
from pathlib import Path
import sys
import zipfile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_package_port as fixtures

port = fixtures.port


@pytest.fixture(scope='module')
def player(tmp_path_factory):
    root = tmp_path_factory.mktemp('receipt-player')
    with pytest.MonkeyPatch.context() as environment:
        environment.setenv('AGENT_RUN_DIR', str(root))
        environment.setenv('AGENT_OUT_DIR', str(root))
        case = fixtures.ExportTests()
        try:
            case.setUp()
            result = case.call()
            assert port.verify_archive(case.destination)['sha256'] == result['sha256']
            yield case
        finally:
            case.doCleanups()


def test_exported_source_actions_are_admitted(player):
    manifest = port.verify_archive(player.destination)
    assert manifest['kind'] == 'player'
    assert manifest['membership_crc_sha256_verified']


@pytest.mark.parametrize('mode', ['resource', 'audio'])
@pytest.mark.parametrize('mutation', [
    'missing-hook', 'unknown-hook', 'hook-list', 'format',
    'instrumenter', 'adapter', 'elf',
])
def test_rehashed_action_receipt_is_rejected_at_the_archive_boundary(player, mode, mutation):
    member = 'diagnostics/build/' + port.COMPILATION_RECEIPT
    with zipfile.ZipFile(player.destination) as archive:
        compilation = json.loads(archive.read(member))
    original = compilation['stages'][mode]
    changed = copy.deepcopy(original)
    assert original['hooks']
    if mutation == 'missing-hook':
        del changed['hooks'][next(iter(changed['hooks']))]
    elif mutation == 'unknown-hook':
        del changed['hooks'][next(iter(changed['hooks']))]
        unknown = next(f'{i:08X}' for i in range(len(original['hooks']) + 1)
                       if f'{i:08X}' not in original['hooks'])
        changed['hooks'][unknown] = 'unbound action'
    elif mutation == 'hook-list':
        changed['hooks'] = list(changed['hooks'])
    elif mutation == 'format':
        changed['format'] = 'unsupported-result'
    elif mutation == 'instrumenter':
        changed['instrumenter_sha256'] = '0' * 64
    elif mutation == 'adapter':
        changed['adapter_sources'] = {}
    else:
        changed['input']['elf_sha256'] = '0' * 64
    compilation['stages'][mode] = changed
    payload = json.dumps(compilation).encode()
    binding = {'size': len(payload), 'sha256': hashlib.sha256(payload).hexdigest()}
    def rebind(manifest):
        manifest['provenance']['native_compilation'] = binding
    mutant = player.rewrite_archive({member: payload}, rebind)
    expected = 'native slice archive transform receipt mismatch: ' + mode
    if mutation == 'instrumenter':
        expected = 'native compilation instrumenter provenance drift: ' + mode
    elif mutation == 'format' and mode == 'audio':
        expected = 'native compilation generator provenance drift: audio'
    with pytest.raises(ValueError, match=expected):
        port.verify_archive(mutant)


def test_resource_receipt_uses_independent_source_inventory_pin(player):
    # The producer imports native_sources to identify the shared disc adapters.
    # Rebinding the tool's manifest row alone must invalidate the actual receipt.
    def rebind(manifest):
        manifest['provenance']['native_slice_tools']['tools/native_sources.py']['sha256'] = '0' * 64

    mutant = player.rewrite_archive({}, rebind)
    with pytest.raises(ValueError, match='native compilation source provenance drift: tools/native_sources.py'):
        port.verify_archive(mutant)
