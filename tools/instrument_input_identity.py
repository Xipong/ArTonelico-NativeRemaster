"""Bounded local source identity for current UI/name/caption input snapshots.

This is a provenance/change detector, not an authorization signature. It never
imports archived code and does not change generated output or PLAYER formats.
"""
from pathlib import Path
import hashlib

CONTRACT = 'at1-instrument-input-sources-v1'
SELF = 'tools/instrument_input_identity.py'
# Reviewed, deliberately conservative local dependencies for these three
# producers. No user-controlled paths, generic import resolver or runtime IO.
UI = (
    'instrument_ui_text_units', 'instrument_text_units', 'compile_native_text_overlay',
    'artonelico_resources', 'at1_lzr', 'game_source_bindings',
    'instrument_battle_pointer_units', 'instrument_recipe_pointer_units',
    'instrument_pointer_units', 'input_source_profiles',
    'instrument_dialogue_pointer_units', 'instrument_fastboot_units',
    'instrument_widescreen_units',
)
ROLES = {
    'ui_text': UI,
    'name_text': (*UI, 'instrument_name_text_units', 'compile_native_ui_text'),
    'texture_label': (*UI, 'instrument_name_text_units', 'compile_native_ui_text',
                      'instrument_texture_label_units', 'build_native_labels',
                      'instrument_hse_dma_units', 'instrument_hse_owner_units'),
}


def capture(project, role):
    if role not in ROLES:
        raise ValueError('unknown input source identity role')
    paths = {SELF, 'config/game-bindings/slps-25604-ui.json'}
    paths.update('tools/' + name + '.py' for name in ROLES[role])
    if role == 'texture_label':
        paths.add('config/game-bindings/slps-25604-texture-labels.json')
    result = {}
    for name in sorted(paths):
        path = Path(project) / name
        if path.is_symlink() or not path.is_file():
            raise ValueError('input source identity missing/unsafe: ' + name)
        with path.open('rb') as stream:
            data = stream.read((1 << 20) + 1)
        if not data or len(data) > 1 << 20:
            raise ValueError('input source identity size: ' + name)
        result[name] = hashlib.sha256(data).hexdigest()
    return {'contract': CONTRACT, 'files': result}


def require_current(binding):
    value = binding.get('source_identity') if isinstance(binding, dict) else None
    if not isinstance(value, dict) or value.get('contract') != CONTRACT:
        raise ValueError('snapshot lacks current source identity; regenerate input snapshot')
