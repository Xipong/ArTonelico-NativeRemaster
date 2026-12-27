"""Export the exact source revisions recorded by an AT benchmark."""
import hashlib
import io
from pathlib import Path
import subprocess
import tarfile

RUNTIME = Path('upstream/runtime')
CORE = RUNTIME / 'core'


def extract_sources(repository, revision, destination, *paths):
    """Hash and extract the consumer archive followed by its pinned runtime, if any."""
    digest = hashlib.sha256()

    def extract(repo, *args):
        data = subprocess.check_output(['git', '-C', repo, 'archive', '--format=tar', *args], timeout=60)
        digest.update(data)
        with tarfile.open(fileobj=io.BytesIO(data)) as tar:
            tar.extractall(destination, filter='data')

    extract(repository, revision, '--', *paths)
    entry = subprocess.check_output(
        ['git', '-C', repository, 'ls-tree', revision, '--', CORE], timeout=60, text=True).split()
    if entry[:2] == ['160000', 'commit']:
        checkout = repository / CORE
        if not (checkout / '.git').exists():
            raise FileNotFoundError(f'Initialize {CORE} to export its pinned revision {entry[2]}')
        extract(checkout, f'--prefix={CORE.as_posix()}/', entry[2])
    return digest.hexdigest()


def runtime_root(source):
    for directory in (source / CORE, source / RUNTIME):
        if (directory / 'engine/vulkan/Cargo.lock').is_file():
            return directory
    raise FileNotFoundError(f'Missing renderer sources in {source}')


def renderer_manifest(source):
    renderer = runtime_root(source) / 'engine/vulkan'
    return {path.relative_to(source).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in renderer.rglob('*') if path.is_file() and 'target' not in path.relative_to(renderer).parts}
