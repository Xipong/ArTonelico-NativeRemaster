"""Exercise the real verifier condition against the current producer roster.

No archived Python is executed. This is not a full PLAYER export fixture.
"""
import ast
import copy
import hashlib
import json
from pathlib import Path
from types import SimpleNamespace
from test_package_port import port

ROOT = Path(__file__).resolve().parents[1]


def tree(name):
    return ast.parse((ROOT / 'tools' / name).read_text())


def literal(module, name):
    node = next(n for n in module.body if isinstance(n, ast.Assign)
                and any(isinstance(t, ast.Name) and t.id == name for t in n.targets))
    return ast.literal_eval(node.value)


def producer_hooks():
    module = tree('instrument_resource_units.py')
    producer = next(n for n in ast.walk(module) if isinstance(n, ast.keyword)
                    and n.arg == 'hooks' and isinstance(n.value, ast.Dict))
    context = {
        'model_resource': SimpleNamespace(SITES=literal(tree('instrument_model_resource_units.py'), 'SITES')),
        'SCENE_QUERIES': literal(tree('instrument_scene_units.py'), 'SCENE_QUERIES'),
        'STRLEN_LOOPS': literal(module, 'STRLEN_LOOPS'),
        'EVENT_VM_BODIES': literal(module, 'EVENT_VM_BODIES'),
        'ITEM_EFFECT_HOOKS': literal(module, 'ITEM_EFFECT_HOOKS'),
        'LOADER': json.loads((ROOT / 'config/native-resource-profile.json').read_text())['loader'],
    }
    return eval(compile(ast.Expression(producer.value), '<actual producer hook expression>', 'eval'), context)


SLICE_HEADERS = ('at1_event_script.hpp', 'at1_event_vm.hpp', 'at1_item_effects.hpp', 'at1_qmap_atlas.hpp')


def rejects(transform, mode='resource', archived_slice_files=SLICE_HEADERS):
    module = tree('package_port.py')
    # Select the innermost condition, not an enclosing ownership branch.
    candidates = [n.test for n in ast.walk(module) if isinstance(n, ast.If)
                  and any(isinstance(x, ast.Constant) and x.value == 'at1-resource-aot-output-v1'
                          for x in ast.walk(n.test))]
    assert len(candidates) == 1
    condition = candidates[0]
    context = {
        'mode': mode, 'transform': transform, 'hook': {'script': {'sha256': 'script'}},
        'adapters': {'native/example': 'digest'},
        'provenance': {'accepted_elf_sha256': 'elf'}, 'previous': None,
        'archived_slice_files': archived_slice_files, 'audio_hook_pcs': port.audio_hook_pcs,
    }
    # Execute the actual local helper and its exact PC constants as well as the
    # verifier condition; a count-only substitute would miss unknown seams.
    roster = [node for node in module.body
              if (isinstance(node, ast.Assign) and any(isinstance(target, ast.Name)
                  and target.id in {'RESOURCE_CURRENT_HOOK_PCS', 'RESOURCE_OPTIONAL_HOOK_PCS'}
                  for target in node.targets))
              or (isinstance(node, ast.FunctionDef) and node.name == 'resource_hook_roster')]
    assert len(roster) == 3
    exec(compile(ast.Module(body=roster, type_ignores=[]), '<actual archive hook roster>', 'exec'), context)
    return eval(compile(ast.Expression(condition), '<actual archive verifier condition>', 'eval'), context)


def receipt():
    return {'format': 'at1-resource-aot-output-v1', 'instrumenter_sha256': 'script',
            'adapter_sources': {'native/example': 'digest'}, 'input': {'elf_sha256': 'elf'},
            'hooks': producer_hooks()}


def test_actual_producer_count_matches_player_verifier():
    current = receipt()
    assert len(current['hooks']) == 35
    assert not rejects(current)
    assert rejects(current, archived_slice_files=())


def test_historical_base_roster_requires_absence_of_campaign_slice_headers():
    archived = receipt()
    for key in ('00195D4C', '00195DA0', '00194FD0', '00195040', '00184FF4', '0031ABE0', '00327DA0', '0015CAB8'):
        del archived['hooks'][key]
    assert not rejects(archived, archived_slice_files=())
    for header in SLICE_HEADERS:
        assert rejects(archived, archived_slice_files=(header,))


def test_arbitrary_thirteen_hook_receipt_is_not_current_policy():
    old = receipt()
    old['hooks'] = dict(list(old['hooks'].items())[:13])
    assert rejects(old)


def test_dropping_all_hse_model_hooks_is_refused_after_receipt_digest_recomputed():
    # Those 13 PCs were once mistaken for the full producer inventory. A
    # current receipt cannot discard all HSE/model seams, even when rehashed.
    changed = receipt()
    retained = (
        '00102298', '0010243C', '001037F0', '001AF104', '001AF14C',
        '00127F08', '00128728', '001B248C', '001B24B0',
        '003D5BB8', '003D70DC', '003D7158', '003D7178',
    )
    changed['hooks'] = {pc: changed['hooks'][pc] for pc in retained}
    assert len(changed['hooks']) == 13
    encoded = json.dumps(changed).encode()
    rebound = {'size': len(encoded), 'sha256': hashlib.sha256(encoded).hexdigest()}
    assert rebound['size'] and len(rebound['sha256']) == 64
    assert rejects(json.loads(encoded))


def test_missing_hook_stays_refused_after_receipt_digest_recomputed():
    current = receipt()
    for key in current['hooks']:
        changed = copy.deepcopy(current)
        del changed['hooks'][key]
        encoded = json.dumps(changed).encode()
        rebound = {'size': len(encoded), 'sha256': hashlib.sha256(encoded).hexdigest()}
        assert rebound['size'] and len(rebound['sha256']) == 64
        assert rejects(json.loads(encoded))


def test_same_count_with_unknown_hook_is_refused():
    current = receipt()
    for key in current['hooks']:
        changed = copy.deepcopy(current)
        del changed['hooks'][key]
        changed['hooks']['0010229C'] = 'unknown seam'
        assert len(changed['hooks']) == len(current['hooks'])
        assert rejects(changed)
    current['hooks'] = list(current['hooks'])
    assert rejects(current)


def test_audio_address_roster_and_other_receipt_guards():
    current = receipt()
    for field in ('format', 'instrumenter_sha256', 'adapter_sources', 'input'):
        changed = copy.deepcopy(current)
        changed[field] = {} if field in ('adapter_sources', 'input') else 'wrong'
        assert rejects(changed)
    current['format'] = 'at1-audio-native-block-v8'
    current['hooks'] = dict.fromkeys(port.audio_hook_pcs(), 'audio')
    assert not rejects(current, 'audio')
    del current['hooks']['003BFEB8']
    assert rejects(current, 'audio')
