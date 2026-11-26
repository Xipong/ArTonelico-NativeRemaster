import hashlib
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import repair_moe_encounter_atlas as atlas


def test_repairs_only_the_alpha_endpoint_in_both_keys(tmp_path, monkeypatch):
    source, fixes = tmp_path / 'original', tmp_path / 'fixes'
    source.mkdir()
    original = bytes(atlas.ALPHA_BLOCK) + atlas.ORIGINAL_ALPHA + bytes.fromhex('7ac6cb5a0d010200')
    monkeypatch.setattr(atlas, 'ORIGINAL_SHA256', hashlib.sha256(original).hexdigest())
    for key in atlas.KEYS:
        (source / key).write_bytes(original)
    monkeypatch.setattr(sys, 'argv', ['repair', str(source), str(fixes)])
    atlas.main()
    assert sorted(p.name for p in fixes.iterdir()) == sorted(atlas.KEYS)
    for key in atlas.KEYS:
        assert (source / key).read_bytes() == original
        fixed = (fixes / key).read_bytes()
        assert fixed[:atlas.ALPHA_BLOCK] == original[:atlas.ALPHA_BLOCK]
        assert fixed[atlas.ALPHA_BLOCK] == 128
        assert fixed[atlas.ALPHA_BLOCK + 1:] == original[atlas.ALPHA_BLOCK + 1:]


def test_rejects_other_revision_before_writing_either_key(tmp_path, monkeypatch):
    source, fixes = tmp_path / 'original', tmp_path / 'fixes'
    source.mkdir()
    valid = bytes(atlas.ALPHA_BLOCK) + atlas.ORIGINAL_ALPHA
    monkeypatch.setattr(atlas, 'ORIGINAL_SHA256', hashlib.sha256(valid).hexdigest())
    (source / atlas.KEYS[0]).write_bytes(valid)
    (source / atlas.KEYS[1]).write_bytes(valid + b'different revision')
    monkeypatch.setattr(sys, 'argv', ['repair', str(source), str(fixes)])
    with pytest.raises(SystemExit, match='2'):
        atlas.main()
    assert not fixes.exists()
