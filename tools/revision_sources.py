"""Read source bytes from an exact project revision, including its pinned modules."""

from io import BytesIO
from pathlib import Path, PurePosixPath
import subprocess
import tarfile


def git(root, *args):
    return subprocess.check_output(['git', '-C', root, *args], timeout=60)


class RevisionSources:
    def __init__(self, root, revision):
        self.root = Path(root)
        self.revision = git(self.root, 'rev-parse', '--verify', '--end-of-options',
                            revision + '^{commit}').decode('ascii').strip()
        self.modules = {}
        rows = git(self.root, 'ls-tree', '-z', self.revision, '--', 'tests', 'upstream/runtime')
        for row in filter(None, rows.split(b'\0')):
            entry, path = row.split(b'\t', 1)
            mode, _, commit = entry.split()
            if mode == b'160000':
                self.modules[PurePosixPath(path.decode('utf-8'))] = commit.decode('ascii')

    def location(self, name):
        path = PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts:
            raise ValueError(f'expected a repository-relative source path: {name}')
        for module, revision in self.modules.items():
            if path.is_relative_to(module):
                if not (self.root / module / '.git').exists():
                    raise ValueError(f'initialize {module} with git submodule update --init')
                return self.root / module, revision, module.as_posix() + '/', path.relative_to(module).as_posix()
        return self.root, self.revision, '', path.as_posix()

    def read(self, name):
        root, revision, _, path = self.location(name)
        return git(root, 'show', f'{revision}:{path}')

    def archive(self, names):
        groups = {}
        for name in names:
            root, revision, prefix, path = self.location(name)
            groups.setdefault((root, revision, prefix), []).append(path)
        archives = [git(root, 'archive', '--format=tar', '--prefix=' + prefix, revision, '--',
                        *([] if '.' in paths else paths))
                    for (root, revision, prefix), paths in groups.items()]
        if len(archives) == 1:
            return archives[0]
        merged = BytesIO()
        with tarfile.open(fileobj=merged, mode='w') as output:
            for archive in archives:
                with tarfile.open(fileobj=BytesIO(archive), mode='r:') as source:
                    for member in source:
                        output.addfile(member, source.extractfile(member) if member.isfile() else None)
        return merged.getvalue()
