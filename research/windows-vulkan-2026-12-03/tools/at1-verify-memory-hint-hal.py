from pathlib import Path
import hashlib
import mmap
import subprocess
import sys


receipt = Path(sys.argv[1])
source, location, checksum_line, _ = receipt.read_text().splitlines()
archive = Path(location)
with archive.open('rb') as binary:
    digest = hashlib.file_digest(binary, 'sha256').hexdigest()
    assert digest == checksum_line.split()[0] == archive.parent.name
    with mmap.mmap(binary.fileno(), 0, access=mmap.ACCESS_READ) as data:
        assert data.find(b'AT1_VULKAN_MEMORY_HINT_QA') >= 0
        assert data.find(b'[at1-vulkan-memory] QA hint=') >= 0
members = subprocess.check_output(['ar', 't', str(archive)], text=True).splitlines()
member = next(name for name in members if name.startswith('at1_wgpu_hal') and name.endswith('.o'))
coff = subprocess.check_output(['ar', 'p', str(archive), member])
description = subprocess.check_output(['file', '-'], input=coff).decode().strip()
assert 'Intel amd64 COFF object file' in description
print(f'source={source} archive_sha256={digest}')
print(f'member={member} format={description}')
print('Vulkan memory hint control and receipt marker are present in the archive')
