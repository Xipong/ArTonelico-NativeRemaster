"""Local snapshot identity, not artifact authenticity or gameplay permission."""
import importlib.util
from pathlib import Path
import shutil

import pytest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('input_identity_test', ROOT/'tools/instrument_input_identity.py')
identity = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(identity)


@pytest.mark.parametrize('role', identity.ROLES)
def test_exact_sources_and_helper_changes(tmp_path, role):
    expected = identity.capture(ROOT, role)
    for name in expected['files']:
        target = tmp_path/name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT/name, target)
    assert identity.capture(tmp_path, role) == expected
    helper = tmp_path/identity.SELF
    helper.write_bytes(helper.read_bytes()+b'\n# changed\n')
    assert identity.capture(tmp_path, role) != expected
    helper.unlink()
    with pytest.raises(ValueError, match='missing/unsafe'):
        identity.capture(tmp_path, role)


@pytest.mark.parametrize('binding', [None, {}, {'source_identity': {}},
                                   {'source_identity': {'contract':'unknown'}}])
def test_old_or_missing_snapshot_is_actionable(binding):
    with pytest.raises(ValueError, match='regenerate input snapshot'):
        identity.require_current(binding)


def test_contract_rejects_unknown_roles():
    with pytest.raises(ValueError, match='unknown'):
        identity.capture(ROOT, '../foreign')


@pytest.mark.parametrize('role,predecessor,changed_helper', [
    ('ui_text','battle_pointer','instrument_battle_pointer_units.py'),
    ('name_text','ui_text','instrument_ui_text_units.py'),
    ('texture_label','audio','instrument_hse_dma_units.py'),
])
def test_actual_snapshot_apply_rejects_changed_sources_and_preserves_aot(tmp_path, role, predecessor, changed_helper):
    import os
    import subprocess
    import sys
    stage_root = os.environ.get('AT1_SNAPSHOT_STAGES')
    elf = os.environ.get('AT1_ELF')
    if not stage_root or not elf:
        pytest.skip('authenticated composed AOT/ELF not supplied')
    # Isolated code copy avoids changing another worker's producer files.
    project = tmp_path/'project'
    shutil.copytree(ROOT/'tools',project/'tools',ignore=shutil.ignore_patterns('__pycache__'))
    shutil.copytree(ROOT/'config',project/'config')
    shutil.copytree(ROOT/'native',project/'native')
    source = Path(stage_root)/('composition-'+predecessor)
    expected = Path(stage_root)/('composition-'+role)
    script = project/'probe.py'
    script.write_text('''import sys,json,importlib,hashlib
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent/'tools'))
role,source,elf,op,output=sys.argv[1:]
m=importlib.import_module('instrument_'+role+'_units')
p=Path(__file__).parent/'binding.json'
if op=='snapshot': p.write_text(json.dumps(m.snapshot(source,elf)))
else: m.instrument(source,output,elf,json.loads(p.read_text()))
''')
    output = tmp_path/'output'
    def run(op):
        return subprocess.run([sys.executable,str(script),role,str(source),elf,op,str(output)],capture_output=True,text=True,timeout=90)
    assert run('snapshot').returncode == 0
    accepted = run('apply')
    assert accepted.returncode == 0, accepted.stderr
    # Same generated AOT bytes; only sidecar input identity is additive.
    assert {p.name:p.read_bytes() for p in output.glob('*.cpp')} == {
        p.name:p.read_bytes() for p in expected.glob('*.cpp')}
    shutil.rmtree(output)
    binding_file = project/'binding.json'
    original_binding = binding_file.read_bytes()
    import json
    for mutation in ('old','missing-helper','wrong-helper','changed-helper'):
        binding=json.loads(original_binding)
        helper=project/'tools'/changed_helper
        before=helper.read_bytes()
        if mutation=='old': binding.pop('source_identity')
        elif mutation=='missing-helper': binding['source_identity']['files'].pop('tools/'+changed_helper)
        elif mutation=='wrong-helper': binding['source_identity']['files']['tools/'+changed_helper]='0'*64
        else: helper.write_bytes(before+b'\n# source identity drift\n')
        binding_file.write_text(json.dumps(binding))
        try:
            rejected=run('apply')
            assert rejected.returncode != 0, mutation
            assert ('regenerate input snapshot' if mutation=='old' else 'binding drift') in rejected.stderr
            assert not output.exists()
        finally:
            helper.write_bytes(before)
    binding_file.write_bytes(original_binding)


from test_native_build_inputs import source_export

def test_current_source_delivery_binds_identity_helper(source_export):
    import test_package_port as ep
    from test_native_build_inputs import args, rewrite_archive
    case = source_export
    build = ep.port.build_helper()
    assert identity.SELF in build.texture_label_source_files(ROOT)
    assert identity.SELF in ep.port.name_source_tools(lambda name:(ROOT/name).read_bytes())
    ep.port.export(args(case))
    for replacement in (None, b'# changed and rehashed\n'):
        with pytest.raises(ValueError, match='missing|binding|mismatch|inventory'):
            ep.port.verify_archive(rewrite_archive(case, {identity.SELF:replacement}))
    assert identity.SELF not in ep.port.name_source_tools(lambda name:b'# historical standalone producer\n')
