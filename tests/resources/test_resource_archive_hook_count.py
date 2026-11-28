"""Exercise the real verifier condition against the current producer roster.

No archived Python is executed. This is not a full PLAYER export fixture.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import ast
import copy
import json
from types import SimpleNamespace
from test_package_port import port

ROOT = Path(__file__).resolve().parents[2]


def tree(name):
    return ast.parse((ROOT / 'tools' / name).read_text())


def literal(module, name):
    node = next(n for n in module.body if isinstance(n, ast.Assign)
                and any(isinstance(t, ast.Name) and t.id == name for t in n.targets))
    return ast.literal_eval(node.value)


def producer_hooks():
    module = tree('instrument_resource_units.py')
    scene = tree('instrument_scene_units.py')
    producer = next(n for n in ast.walk(module) if isinstance(n, ast.keyword)
                    and n.arg == 'hooks' and isinstance(n.value, ast.Dict))
    context = {
        'model_resource': SimpleNamespace(SITES=literal(tree('instrument_model_resource_units.py'), 'SITES')),
        'SCENE_QUERIES': literal(scene, 'SCENE_QUERIES'),
        'FIELD_CAMERA_HOOKS': literal(scene, 'FIELD_CAMERA_HOOKS'),
        'STRLEN_CONTINUATIONS': literal(module, 'STRLEN_CONTINUATIONS'),
        'MEMSET_CONTINUATIONS': literal(module, 'MEMSET_CONTINUATIONS'),
        'EVENT_VM_BODIES': literal(module, 'EVENT_VM_BODIES'),
        'ITEM_EFFECT_HOOKS': literal(module, 'ITEM_EFFECT_HOOKS'),
        'LOADER': json.loads((ROOT / 'config/native-resource-profile.json').read_text())['loader'],
    }
    return eval(compile(ast.Expression(producer.value), '<actual producer hook expression>', 'eval'), context)


SLICE_HEADERS = ('at1_event_script.hpp', 'at1_event_vm.hpp', 'at1_item_effects.hpp',
                 'at1_qmap_atlas.hpp', 'at1_qmap_motion.hpp', 'at1_field_camera.hpp')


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
    assert not rejects(current)
    assert rejects(current, archived_slice_files=())


def test_base_roster_requires_absence_of_optional_campaign_slice_headers():
    archived = receipt()
    for header in SLICE_HEADERS:
        for key in port.RESOURCE_OPTIONAL_HOOK_PCS[header]:
            del archived['hooks'][key]
    assert not rejects(archived, archived_slice_files=())
    for header in SLICE_HEADERS:
        assert rejects(archived, archived_slice_files=(header,))


def test_historical_qmap_atlas_does_not_imply_native_motion():
    archived = receipt()
    headers = tuple(name for name in SLICE_HEADERS if name != 'at1_qmap_motion.hpp')
    assert rejects(archived, archived_slice_files=headers)
    del archived['hooks']['0015C324']
    assert not rejects(archived, archived_slice_files=headers)
    assert rejects(archived)


def test_each_missing_hook_is_refused():
    current = receipt()
    for key in current['hooks']:
        changed = copy.deepcopy(current)
        del changed['hooks'][key]
        assert rejects(changed)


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
