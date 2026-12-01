"""Private fixture selection never opts in through the checkout or cwd."""
from retail_test_inputs import private_path


def test_unconfigured_input_stays_absent(monkeypatch, tmp_path):
    monkeypatch.delenv('AT1_PRIVATE_ROOT', raising=False)
    monkeypatch.delenv('AT1_ELF', raising=False)
    monkeypatch.chdir(tmp_path)
    (tmp_path / 'retail-files').mkdir()
    (tmp_path / 'retail-files/SLPS_256.04').write_bytes(b'unselected input')
    assert private_path('retail-files/SLPS_256.04', 'AT1_ELF') is None


def test_explicit_private_bundle_selects_its_layout(monkeypatch, tmp_path):
    monkeypatch.setenv('AT1_PRIVATE_ROOT', str(tmp_path))
    monkeypatch.delenv('AT1_ELF', raising=False)
    assert private_path('retail-files/SLPS_256.04', 'AT1_ELF') == tmp_path / 'retail-files/SLPS_256.04'


def test_specific_inputs_override_private_bundle_in_order(monkeypatch, tmp_path):
    monkeypatch.setenv('AT1_PRIVATE_ROOT', str(tmp_path / 'private'))
    monkeypatch.setenv('AT1_GENERATED', str(tmp_path / 'raw'))
    monkeypatch.setenv('AT1_WIDE_GENERATED', str(tmp_path / 'text-stage'))
    assert private_path('generated/retail', 'AT1_WIDE_GENERATED', 'AT1_GENERATED') == tmp_path / 'text-stage'
    monkeypatch.delenv('AT1_WIDE_GENERATED')
    assert private_path('generated/retail', 'AT1_WIDE_GENERATED', 'AT1_GENERATED') == tmp_path / 'raw'
