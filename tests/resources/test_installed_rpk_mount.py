"""Read a named resource and the logical program from a split installation."""
import hashlib
from pathlib import Path
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(PROJECT / 'tools'), str(PROJECT / 'tests')]
from native_fixture_build import runtime_core
import install_rpk_assets as rpk
import program_image


def check_boot_catalog(tmp_path, compiler):
    boot = (PROJECT / 'game-data/boot.elf').read_bytes()
    for relative, data in program_image.split(boot).items():
        path = tmp_path / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    assert not (tmp_path / 'boot.elf').exists()
    for _, size, name in rpk._elf_rows(boot):
        file = tmp_path / rpk.PHYSICAL_PATH / name
        file.parent.mkdir(parents=True, exist_ok=True)
        with file.open('wb') as stream:
            stream.truncate(size)
            if name == 'Event/1.evd':
                stream.write(b'opening event')

    start = len(boot)
    (tmp_path / '_disc').mkdir()
    with (tmp_path / '_disc/prefix.bin').open('wb') as stream:
        stream.truncate(rpk.COMPONENT_OFFSET - start)
        stream.write(b'\x37' * (-start % 2048))
    layout = tmp_path / 'disc.at1layout'
    layout.write_text(
        f'AT1LAY01\n{rpk.COMPONENT_OFFSET + rpk.ARCHIVE_BYTES}\t{"0"*64}\n'
        f'0\t{start}\t{rpk.ELF_SHA256}\tboot.elf\n'
        f'{start}\t{rpk.COMPONENT_OFFSET-start}\t{"0"*64}\t_disc/prefix.bin\n'
        f'{rpk.COMPONENT_OFFSET}\t{rpk.ARCHIVE_BYTES}\t{rpk.ARCHIVE_SHA256}\t{rpk.COMPONENT_PATH}\n',
        encoding='ascii', newline='\n')
    exe = tmp_path / ('mount.exe' if sys.platform == 'win32' else 'mount')
    subprocess.run([compiler, *(['-static'] if sys.platform == 'win32' else []), '-std=c++20', '-O2', '-pthread', '-I', PROJECT/'native',
                    '-I', runtime_core()/'runtime/include', PROJECT/'tests/resources/installed_rpk_mount.cpp',
                    PROJECT/'native/at1_game_data_layout.cpp', '-o', exe], check=True)
    # A caller-controlled index cannot authorize a different retail-sized
    # program, even with a matching row hash and an intact RPK catalog.
    metadata = tmp_path / 'system/disc.at1meta'
    original = metadata.read_bytes()
    forged = boot[:-1] + bytes([boot[-1] ^ 1])
    metadata.write_bytes(original[:-1] + forged[-1:])
    admitted = layout.read_bytes()
    layout.write_bytes(admitted.replace(rpk.ELF_SHA256.encode(), hashlib.sha256(forged).hexdigest().encode()))
    subprocess.run([exe, layout, 'reject'], check=True)
    metadata.write_bytes(original)
    # The original bytes must also match the row, not just the retail digest.
    subprocess.run([exe, layout, 'reject'], check=True)
    layout.write_bytes(admitted)
    subprocess.run([exe, layout], check=True)


def test_boot_catalog_selects_installed_resource(tmp_path):
    check_boot_catalog(tmp_path, 'g++')


def check_windows_relative_open(tmp_path, compiler):
    exe = tmp_path / 'relative-open.exe'
    subprocess.run([compiler, '-static', '-std=c++20', '-O2', '-I', runtime_core()/'runtime/include',
                    PROJECT/'tests/resources/relative_file_win32.cpp', '-o', exe], check=True)
    subprocess.run([exe, tmp_path / 'relative-files'], check=True, timeout=30)


def test_inflight_read_and_reopen_own_separate_layouts(tmp_path):
    if sys.platform != 'linux':
        import pytest
        pytest.skip('controls Linux positioned I/O with the linker wrapper')
    indices = []
    for letter in ('A', 'B'):
        root = tmp_path / letter
        # The linker wrapper blocks a real positioned module read. The program
        # is already immutable by the time the first lease is issued.
        (root / 'system/MODULES').mkdir(parents=True)
        module = letter.encode() * 2048
        (root / 'system/MODULES/TASK.IRX').write_bytes(module)
        boot = b'\x7fELF\x01\x01\x01'.ljust(2048, letter.encode())
        for name, payload in program_image.split(boot).items():
            (root / name).write_bytes(payload)
        index = root / 'disc.at1layout'
        index.write_text(f'AT1LAY01\n4096\t{"0"*64}\n'
                         f'0\t2048\t{hashlib.sha256(module).hexdigest()}\tsystem/MODULES/TASK.IRX\n'
                         f'2048\t2048\t{hashlib.sha256(boot).hexdigest()}\tboot.elf\n')
        indices.append(index)
    exe = tmp_path / 'reader'
    subprocess.run(['g++', '-std=c++20', '-O2', '-pthread', '-I', PROJECT/'native',
                    '-I', runtime_core()/'runtime/include', PROJECT/'tests/resources/layout_reader_lifetime.cpp',
                    PROJECT/'native/at1_game_data_layout.cpp', '-Wl,--wrap=pread', '-o', exe], check=True)
    subprocess.run([exe, *indices], check=True, timeout=15)


if __name__ == '__main__':
    from tempfile import TemporaryDirectory
    from check_windows_source import pinned_compiler

    compiler = pinned_compiler(Path(sys.argv[1]))
    with TemporaryDirectory() as directory:
        check_boot_catalog(Path(directory), compiler)
        check_windows_relative_open(Path(directory), compiler)
