#!/usr/bin/env python3
"""Check first-party Markdown links, anchors and Python command paths offline."""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import unicodedata
from urllib.parse import unquote


ROOT = Path(__file__).resolve().parents[1]
EXTERNAL = re.compile(r'[a-zA-Z][\w+.-]*:|//')
LINK = re.compile(r'\]\(([^\s)]+)(?:\s+["\'][^)]*)?\)')
SCRIPT = re.compile(r'\b(?:upstream/runtime/core/)?(?:tools|tests)/[A-Za-z0-9_./-]+\.py\b')
VENDORED = frozenset(('third_party', 'third-party', 'vendor', 'external'))


def repository_files(root: Path) -> set[Path]:
    if (root / '.git').exists():
        names = subprocess.check_output(
            ['git', 'ls-files', '--cached', '--others', '--exclude-standard', '-z'],
            cwd=root).decode().split('\0')
        files = {root / name for name in names if name}
        core = root / 'upstream/runtime/core'
        if core in files and (core / '.git').exists():
            members = subprocess.check_output(['git', 'ls-files', '-z'], cwd=core).decode().split('\0')
            files.update(core / name for name in members if name)
        return files
    # An extracted SOURCE has no Git metadata. Do not walk arbitrary build trees.
    paths = set(root.glob('*'))
    paths.update(root / name for name in ('.github/AGENTS.md', 'game-data/AGENTS.md'))
    for directory in ('docs', 'localization', 'native', 'tools', 'tests', 'config', 'assets', 'upstream'):
        paths.update((root / directory).rglob('*'))
    return {path for path in paths if path.is_file()}


def markdown_lines(text: str):
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        marker = re.match(r'^\s*(`{3,}|~{3,})(.*)$', line)
        if marker:
            token, language = marker.groups()
            if fence is None:
                fence = (token[0], len(token), language.strip().lower())
            elif token[0] == fence[0] and len(token) >= fence[1]:
                fence = None
            continue
        yield number, line, fence[2] if fence else None


def heading_anchors(text: str) -> set[str]:
    anchors = set()
    for _, line, fence in markdown_lines(text):
        if fence is not None:
            continue
        anchors.update(re.findall(r'<a\s[^>]*(?:id|name)=["\']([^"\']+)', line))
        match = re.match(r'^#{1,6}\s+(.+?)(?:\s+#+)?$', line)
        if not match:
            continue
        title = re.sub(r'<[^>]+>', '', match[1].strip().lower()).replace('`', '')
        title = re.sub(r'\[([^]]+)\]\([^)]*\)', r'\1', title)
        slug = ''.join(c for c in title if c in '-_ ' or unicodedata.category(c)[0] in 'LNM').replace(' ', '-')
        anchor, suffix = slug, 0
        while anchor in anchors:
            suffix += 1
            anchor = f'{slug}-{suffix}'
        anchors.add(anchor)
    return anchors


def check(root: Path) -> tuple[list[str], int, int]:
    root = root.resolve()
    files = repository_files(root)
    core = root / 'upstream/runtime/core'
    anchors = {}
    errors, links, commands = [], 0, 0
    for path in sorted(files):
        rel = path.relative_to(root).as_posix()
        if path.suffix != '.md' or VENDORED.intersection(path.relative_to(root).parts) or not path.is_file():
            continue
        command_root = core if path.is_relative_to(core) else root
        for number, line, fence in markdown_lines(path.read_text(encoding='utf-8')):
            if fence is None:
                for match in LINK.finditer(line):
                    link = unquote(match[1].strip('<>'))
                    if EXTERNAL.match(link):
                        continue
                    target_name, _, fragment = link.partition('#')
                    target = (path.parent / target_name).resolve() if target_name else path.resolve()
                    links += 1
                    if not target.is_relative_to(root):
                        errors.append(f'{rel}:{number}: link escapes repository: {link}')
                    elif not target.exists():
                        errors.append(f'{rel}:{number}: missing link: {link}')
                    elif target.is_file() and target not in files:
                        errors.append(f'{rel}:{number}: link is not a source file: {link}')
                    elif fragment and target.suffix == '.md' and target.is_file():
                        if target not in anchors:
                            anchors[target] = heading_anchors(target.read_text(encoding='utf-8'))
                        if fragment not in anchors[target]:
                            errors.append(f'{rel}:{number}: missing anchor: {link}')
            # These are path checks, not a claim that private inputs or every
            # command-line option are available. Check literal script paths
            # on continuation lines and in inline route references too.
            snippets = [line] if fence in ('sh', 'bash', 'shell', 'powershell', 'ps1', 'bat') else (
                re.findall(r'`([^`]+)`', line) if fence is None else [])
            for snippet in snippets:
                for script in SCRIPT.findall(snippet):
                    if '...' in script:
                        continue
                    commands += 1
                    if not (command_root / script).is_file():
                        errors.append(f'{rel}:{number}: missing command script: {script}')
    return errors, links, commands


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args(argv)
    errors, links, commands = check(args.root)
    for error in errors:
        print(error)
    print(f'{links} local links/anchors, {commands} command paths; {len(errors)} unresolved')
    return bool(errors)


if __name__ == '__main__':
    raise SystemExit(main())
