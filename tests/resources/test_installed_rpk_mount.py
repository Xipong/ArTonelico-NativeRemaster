"""Read a named resource with the retail executable's resource catalog."""
from pathlib import Path
import shutil
import subprocess
import sys

PROJECT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(PROJECT / 'tools'), str(PROJECT / 'tests')]
from native_fixture_build import runtime_core
import install_rpk_assets as rpk


def check_boot_catalog(tmp_path, compiler):
    boot = tmp_path / 'boot.elf'
    shutil.copyfile(PROJECT / 'game-data/boot.elf', boot)
    for _, size, name in rpk._elf_rows(boot.read_bytes()):
        file = tmp_path / rpk.PHYSICAL_PATH / name
        file.parent.mkdir(parents=True, exist_ok=True)
        with file.open('wb') as stream:
            stream.truncate(size)
            if name == 'Event/1.evd':
                stream.write(b'opening event')

    start = boot.stat().st_size
    (tmp_path / '_disc').mkdir()
    with (tmp_path / '_disc/prefix.bin').open('wb') as stream:
        stream.truncate(rpk.COMPONENT_OFFSET - start)
    layout = tmp_path / 'disc.at1layout'
    layout.write_text(
        f'AT1LAY01\n{rpk.COMPONENT_OFFSET + rpk.ARCHIVE_BYTES}\t{"0"*64}\n'
        f'0\t{start}\t{rpk.ELF_SHA256}\tboot.elf\n'
        f'{start}\t{rpk.COMPONENT_OFFSET-start}\t{"0"*64}\t_disc/prefix.bin\n'
        f'{rpk.COMPONENT_OFFSET}\t{rpk.ARCHIVE_BYTES}\t{rpk.ARCHIVE_SHA256}\t{rpk.COMPONENT_PATH}\n',
        encoding='ascii', newline='\n')
    exe = tmp_path / ('mount.exe' if sys.platform == 'win32' else 'mount')
    subprocess.run([compiler, *(['-static'] if sys.platform == 'win32' else []), '-std=c++20', '-O2', '-I', PROJECT/'native',
                    '-I', runtime_core()/'runtime/include', PROJECT/'tests/resources/installed_rpk_mount.cpp',
                    PROJECT/'native/at1_game_data_layout.cpp', '-o', exe], check=True)
    subprocess.run([exe, layout], check=True)


def test_boot_catalog_selects_installed_resource(tmp_path):
    check_boot_catalog(tmp_path, 'g++')


def check_windows_relative_open(tmp_path, compiler):
    exe = tmp_path / 'relative-open.exe'
    subprocess.run([compiler, '-static', '-std=c++20', '-O2', '-I', PROJECT/'native',
                    PROJECT/'tests/resources/relative_file_win32.cpp', '-o', exe], check=True)
    subprocess.run([exe, tmp_path / 'relative-files'], check=True, timeout=30)


def test_inflight_read_and_reopen_own_separate_layouts(tmp_path):
    if sys.platform != 'linux':
        import pytest
        pytest.skip('controls Linux positioned I/O with the linker wrapper')
    indices = []
    for letter in ('A', 'B'):
        root = tmp_path / letter
        root.mkdir()
        (root / 'boot.elf').write_bytes(letter.encode() * 2048)
        index = root / 'disc.at1layout'
        index.write_text(f'AT1LAY01\n2048\t{"0"*64}\n0\t2048\t{"0"*64}\tboot.elf\n')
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
