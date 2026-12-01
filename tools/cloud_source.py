#!/usr/bin/env python3
"""Prepare an exact-revision contributor SOURCE with the existing ZIP exporter.

Only maintainer-machine path defaults and a private diagnostic handoff are
removed in a disposable checkout. No local edits or ignored files are used.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
HANDOFF = 'tests/in_game_settings_handoff.json'
LOCAL_ROOTS = (
    (rb'/home/[^/\s\'"\\]+/agent-work-main\b', b'/opt/at1-workspace'),
    (rb'/home/[^/\s\'"\\]+/\.hermes\b', b'/opt/at1-local-cache'),
    (rb'/mnt/[a-z]/Users/[^/\s\'"\\]+', b'/opt/at1-windows-profile'),
)
# Catch other user-specific paths/credential markers rather than publishing
# them. The portable-runner redaction test uses an invented `private-user`;
# examples deliberately use `me` or the conventional Steam Deck user `deck`.
PRIVATE = re.compile(
    rb'/home/(?!private-user/|deck/)[A-Za-z0-9._-]+/'
    rb'|(?:[A-Za-z]:[/\\]+Users[/\\]+|/Users/)(?!(?:me|private-user)[/\\])[A-Za-z0-9._-]+[/\\]'
    rb'|-----BEGIN (?:[A-Z0-9]+ )*PRIVATE KEY-----'
    rb'|\b(?:gh[pousr]_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,}|AKIA[A-Z0-9]{16})\b',
    re.IGNORECASE,
)
PAYLOAD_SUFFIXES = {
    '.iso', '.elf', '.cue', '.chd', '.rpk', '.evd', '.at1layout', '.at1pak',
    '.at1pack', '.at1res', '.at1ru', '.at1ui', '.at1labels', '.at1text', '.dds',
    '.png', '.jpg', '.webp', '.gif', '.mp4', '.wav', '.flac', '.afs', '.zip',
    '.7z', '.bin', '.ps2', '.mcr', '.exe', '.dll', '.so', '.a', '.o', '.pdb',
    '.jsonl', '.ndjson', '.log', '.pem', '.key',
}
CAPTION_FONT = 'localization/ru-opening/typeface/DaysOne-Regular.ttf'
SOURCE_AGENT_DOCS = frozenset({'.github/AGENTS.md', 'game-data/AGENTS.md'})
# Keep the author's caption inputs without checking out the adjacent
# generated translation packs or any future, unreviewed locale payloads.
SOURCE_CHECKOUT = ('\n'.join((
    '/*',
    '!/.github/*',
    '/.github/AGENTS.md',
    '!/game-data/*',
    '/game-data/AGENTS.md',
    '!/localization/ru-opening/*',
    '/localization/ru-opening/menu-labels.json',
    '/localization/ru-opening/typeface/',
    '!/localization/ru-opening/typeface/*',
    f'/{CAPTION_FONT}',
    '/localization/ru-opening/typeface/OFL.txt',
)) + '\n').encode()
# These are the only intended non-text assets, independently bound by SOURCE.
ART_ASSETS = {
    'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf',
    'assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf',
    CAPTION_FONT,
    *(f'assets/cursors/at1-crystal-{size}.rgba' for size in (32, 48, 64)),
}


def git(*args: str | Path, cwd: Path = ROOT) -> bytes:
    return subprocess.check_output(['git', '-C', cwd, *args])


def stage_maintainer_paths(checkout: Path) -> None:
    (checkout / HANDOFF).unlink(missing_ok=True)
    # Search tracked files only. Grep's path-only result avoids printing the
    # old defaults; canonical runtime bytes must remain protected and exact.
    matches = subprocess.run(['git', '-C', checkout, 'grep', '-IlzE',
                              '/home/[^/]+/(agent-work-main|\\.hermes)|/mnt/[a-z]/Users/'],
                             stdout=subprocess.PIPE, check=False)
    if matches.returncode not in (0, 1):
        raise ValueError('cannot inventory maintainer paths in staged source')
    for name in matches.stdout.decode().split('\0')[:-1]:
        if name.startswith('upstream/runtime/'):
            raise ValueError(f'remove the maintainer path from the bound source first: {name}')
        path = checkout / name
        data = path.read_bytes()
        clean = data
        for marker, replacement in LOCAL_ROOTS:
            clean = re.sub(marker, replacement, clean)
        if clean != data:
            path.write_bytes(clean)


def check_members(path: Path) -> None:
    """Contributor guard in addition to, not instead of, SOURCE verification."""
    with zipfile.ZipFile(path) as archive:
        for member in archive.infolist():
            name = PurePosixPath(member.filename)
            parts = [part.casefold() for part in name.parts]
            if ((name.as_posix() not in SOURCE_AGENT_DOCS
                 and any(part in {'.github', 'game-data', 'hd-art', 'captures', 'snapshots', 'saves', 'diagnostics',
                                  '.git', '.env', '.ssh', '.aws', '.gnupg'} for part in parts))
                    or name.as_posix() == HANDOFF
                    or (name.suffix.casefold() in PAYLOAD_SUFFIXES
                        and name.as_posix() != 'config/resource-pack.example.at1pack')):
                raise ValueError(f'non-contributor archive member: {name}')
            if name.as_posix() in ART_ASSETS:
                continue  # OFL fonts and authored cursor, bound by the exporter.
            data = archive.read(member)
            if (name.suffix.casefold() in {'.ttf', '.rgba'} or b'\0' in data or PRIVATE.search(data)
                    or any(re.search(marker, data) for marker, _ in LOCAL_ROOTS)):
                raise ValueError(f'review binary content or private paths/credentials in archive member: {name}')


def make_source(revision: str, destination: Path) -> dict:
    if not re.fullmatch(r'[0-9a-f]{40}', revision) or git('rev-parse', '--verify', revision + '^{commit}').decode().strip() != revision:
        raise ValueError('an exact reviewed 40-character commit SHA is required')
    parent = destination.parent.resolve(strict=True)
    destination = parent / destination.name
    if (destination.suffix.casefold() != '.zip' or destination.is_relative_to(ROOT)
            or destination.exists() or destination.is_symlink()):
        raise ValueError('destination must be a new .zip file outside the checkout')
    with tempfile.TemporaryDirectory(prefix='at1-source-checkout-') as temporary:
        checkout = Path(temporary) / 'source checkout'
        git('clone', '--quiet', '--shared', '--no-checkout', '--', ROOT, checkout)
        git('config', '--local', 'core.autocrlf', 'false', cwd=checkout)
        subprocess.run(['git', '-C', checkout, 'sparse-checkout', 'set', '--no-cone', '--stdin'],
                       input=SOURCE_CHECKOUT, check=True)
        git('checkout', '--quiet', '--detach', revision, cwd=checkout)
        stage_maintainer_paths(checkout)
        # Keep the candidate off the final path until BOTH validations pass.
        # The temporary ZIP and final path share a volume; publish without replacement.
        with tempfile.TemporaryDirectory(prefix='.at1-cloud-source-', dir=parent) as export_dir:
            candidate = Path(export_dir) / 'SOURCE.zip'
            # This wrapper owns and cleans both directories, even in CI or a
            # contributor environment without the workspace's storage runner.
            export_env = dict(os.environ, AGENT_RUN_DIR=temporary, AGENT_OUT_DIR=export_dir)
            result = subprocess.run([
                sys.executable, '-B', checkout / 'tools/package_port.py', '--source-only',
                '--runtime-source', checkout / 'upstream/runtime', '--destination', candidate,
            ], cwd=checkout, env=export_env, stdout=subprocess.PIPE, check=False)
            try:
                receipt = json.loads(result.stdout)
            except (UnicodeError, ValueError) as error:
                raise ValueError(f'canonical SOURCE exporter returned invalid JSON (exit {result.returncode})') from error
            if result.returncode:
                detail = receipt.get('error') if isinstance(receipt, dict) else None
                if isinstance(detail, str):
                    message = PRIVATE.sub(b'<redacted>', detail.encode('utf-8', errors='replace'))[:1200]
                    detail = json.dumps(message.decode('utf-8', errors='replace'), ensure_ascii=False)
                else:
                    detail = 'no structured error'
                raise ValueError(f'canonical SOURCE exporter refused (exit {result.returncode}): {detail}')
            if (not isinstance(receipt, dict) or receipt.get('kind') != 'source'
                    or receipt.get('membership_crc_sha256_verified') is not True
                    or receipt['provenance']['runtime_source']['revision'] != revision):
                raise ValueError('canonical exporter did not verify SOURCE for the requested revision')
            check_members(candidate)
            os.link(candidate, destination)
    return {'kind': 'source', 'revision': revision, **{key: receipt[key] for key in ('sha256', 'size', 'files')}}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--revision', required=True, help='exact reviewed Git commit SHA')
    parser.add_argument('--destination', type=Path, required=True, help='new ZIP outside the checkout; parent must exist')
    args = parser.parse_args()
    try:
        print(json.dumps(make_source(args.revision, args.destination)))
    except (OSError, ValueError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        print(f'cloud SOURCE refused: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
