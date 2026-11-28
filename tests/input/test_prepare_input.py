import importlib.util
from pathlib import Path
import struct
import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('prepare_input', ROOT / 'tools' / 'prepare_input.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


@pytest.mark.parametrize('text,expected', [
    (b'BOOT2 = cdrom0:\\SLPS_256.04;1\r\nVER = 0.01\r\nVMODE = NTSC', 'SLPS_256.04'),
    (b'\xef\xbb\xbfboot2\t= cdrom0:\\SLUS_214.45;1\n', 'SLUS_214.45'),
    (b'BOOT2=cdrom0:SLPS_256.04;1\n', 'SLPS_256.04'),
])
def test_boot_program_accepts_real_ps2_forms(text, expected):
    assert module.boot_program(text) == expected


@pytest.mark.parametrize('text', [
    b'', b'BOOT2 = host:SLPS_256.04;1\n', b'BOOT2=cdrom0:\\../SLPS_256.04;1\n',
    b'BOOT2=cdrom0:\\*.ELF;1\n', b'BOOT2=cdrom0:\\SLPS_256.04;1\nBOOT2=cdrom0:\\SLUS_214.45;1\n',
])
def test_boot_program_refuses_ambiguous_or_unsafe_identity(text):
    with pytest.raises(ValueError):
        module.boot_program(text)


def test_elf_header_fields_are_not_confused_with_file_offsets(tmp_path):
    ident = b'\x7fELF\x01\x01\x01' + bytes(9)
    data = struct.pack('<16sHHIIIIIHHHHHH', ident, 2, 8, 1, 0x10001c, 52, 500,
                       0x20920001, 52, 32, 1, 40, 39, 38)
    path = tmp_path / 'SLPS_256.04'
    path.write_bytes(data)
    header = module.elf_header(path)
    assert header['entry'] == '0x0010001c'
    assert header['flags'] == '0x20920001'
    assert header['program_headers'] == 1
    assert header['section_headers'] == 39
    assert header['sha256'] == module.sha256_file(path)


def test_elf_header_rejects_truncated_or_wrong_architecture(tmp_path):
    path = tmp_path / 'bad'
    path.write_bytes(b'\x7fELF')
    with pytest.raises(ValueError):
        module.elf_header(path)
    ident = b'\x7fELF\x01\x01\x01' + bytes(9)
    path.write_bytes(struct.pack('<16sHHIIIIIHHHHHH', ident, 2, 3, 1, 0, 52, 0, 0, 52, 32, 0, 40, 0, 0))
    with pytest.raises(ValueError, match='MIPS'):
        module.elf_header(path)
