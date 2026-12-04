"""Contributor hygiene fixtures; no retail data or local machine paths."""
from pathlib import Path
import sys
import zipfile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import cloud_source as cloud


@pytest.mark.parametrize(('name', 'data'), [
    ('tests/generated.dds', b'not real art'),
    ('docs/snapshots/renamed.txt', b'not a real capture'),
    ('notes.md', b'/ho' + b'me/reviewer/Downloads/private.dat'),
    ('fixtures/source.txt', b'mislabeled\0binary'),
    ('tests/retail-font.ttf', b'mislabeled'),
    ('notes.md', b'-----BEGIN OPENSSH ' + b'PRIVATE KEY-----'),
    ('.github/workflows/ci.yml', b'name: must-not-ship'),
    ('.github/notes.md', b'not an approved scoped instruction'),
    ('game-data/notes.md', b'not an approved scoped instruction'),
    ('game-data/boot.elf', b'not a real ELF'),
    ('game-data/AGENTS.md', b'mislabeled\0binary'),
])
def test_contributor_guard_refuses_unshareable_member(tmp_path, name, data):
    archive = tmp_path / 'candidate.zip'
    with zipfile.ZipFile(archive, 'w') as bundle:
        bundle.writestr(name, data)
    with pytest.raises(ValueError, match='archive member'):
        cloud.check_members(archive)


def test_contributor_guard_accepts_synthetic_config_and_platform_example(tmp_path):
    archive = tmp_path / 'candidate.zip'
    with zipfile.ZipFile(archive, 'w') as bundle:
        bundle.writestr('config/resource-pack.example.at1pack', 'AT1PACK1\n')
        bundle.writestr('docs/examples.md', 'Conventional Deck example: /home/deck/Games\n')
        bundle.writestr(cloud.CAPTION_FONT, b'\0synthetic font bytes')
        bundle.writestr('.github/AGENTS.md', '# CI instructions\n')
        bundle.writestr('game-data/AGENTS.md', '# Component instructions\n')
    cloud.check_members(archive)


def test_contributor_checkout_reads_exact_remote_revision_from_shallow_clone(tmp_path):
    repo = tmp_path / 'repository'
    contributor = tmp_path / 'contributor'
    export = tmp_path / 'export'
    cloud.git('init', '-q', repo, cwd=tmp_path)
    cloud.git('config', 'user.name', 'Fixture', cwd=repo)
    cloud.git('config', 'user.email', 'fixture@example.invalid', cwd=repo)
    cloud.git('commit', '--allow-empty', '-qm', 'Base', cwd=repo)
    cloud.git('clone', '-q', '--depth=1', repo.as_uri(), contributor, cwd=tmp_path)
    source = (
        '.github/AGENTS.md',
        'game-data/AGENTS.md',
        'localization/ru-opening/menu-labels.json',
        cloud.CAPTION_FONT,
        'localization/ru-opening/typeface/OFL.txt',
    )
    excluded = (
        '.github/workflows/ci.yml',
        '.github/notes.md',
        'game-data/notes.md',
        'game-data/game.elf',
        'localization/ru-opening/opening.at1ru',
        'localization/ru-opening/nemo.at1pack',
        'localization/ru-opening/typeface/unreviewed.ttf',
    )
    for name in (*source, *excluded):
        path = repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('fixture\n')
    cloud.git('add', '.', cwd=repo)
    cloud.git('commit', '-qm', 'Reviewed tree', cwd=repo)
    revision = cloud.git('rev-parse', 'HEAD', cwd=repo).decode().strip()
    cloud.git('fetch', '-q', '--depth=1', 'origin', 'HEAD:refs/remotes/origin/reviewed', cwd=contributor)
    cloud.checkout_source(contributor, revision, export)
    assert cloud.git('rev-parse', 'HEAD', cwd=export).decode().strip() == revision
    assert all((export / name).read_text() == 'fixture\n' for name in source)
    assert not any((export / name).exists() for name in excluded)
