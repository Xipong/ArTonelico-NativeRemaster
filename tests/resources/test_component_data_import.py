"""Synthetic retail-shaped ISO tests through the real producer/validator."""
import errno
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import build_component_data as cd


S = 2048


def dual(value, width):
    return value.to_bytes(width, 'little') + value.to_bytes(width, 'big')


def record(name, sector, size, directory=False):
    name = name if isinstance(name, bytes) else name.encode('ascii')
    width = 33 + len(name) + (len(name) % 2 == 0)
    r = bytearray(width)
    r[0] = width
    r[2:10] = dual(sector, 4)
    r[10:18] = dual(size, 4)
    r[25] = 2 if directory else 0
    r[28:32] = dual(1, 2)
    r[32] = len(name)
    r[33:33+len(name)] = name
    return r


def digest(data):
    return hashlib.sha256(data).hexdigest()


def invented_stream():
    tracks = {'first.adx': b'first-track' * 93, 'second.adx': b'S' * 2048, 'THIRD.adx': b'third-track' * 95}
    raw = bytearray(b'_' * (5 * S))
    struct.pack_into('<4sI', raw, 0, b'AFS\0', len(tracks))
    names_at = 4 * S
    left, gaps = 0, []
    for i, (name, payload) in enumerate(tracks.items()):
        start = (i + 1) * S
        struct.pack_into('<II', raw, 8 + 8 * i, start, len(payload))
        struct.pack_into('<32s', raw, names_at + i * 48, name.encode())
        raw[start:start + len(payload)] = payload
        gaps.append((left, start))
        left = start + len(payload)
    struct.pack_into('<II', raw, 8 + 8 * len(tracks), names_at, len(tracks) * 48)
    gaps.append((left, len(raw)))
    return bytes(raw), tracks, b''.join(raw[begin:end] for begin, end in gaps)


def invented_rpk(elf_header):
    raw = bytearray(3 * S + 137)
    elf = bytearray(256)
    elf[:len(elf_header)] = elf_header
    va, table_offset, names_at = 0x100000, 96, 140
    files = {}
    for i, (at, size, name) in enumerate(((S, 171, 'Event/open.evd'), (2*S, 1233, 'res/picture/file.lzr'))):
        encoded = name.encode('ascii') + b'\0'
        struct.pack_into('<III', elf, table_offset + 12*i, va + names_at, at // S, size)
        elf[names_at:names_at + len(encoded)] = encoded
        names_at += len(encoded)
        files[name] = bytes(n % 251 for n in range(size))
        raw[at:at + size] = files[name]
    raw = bytes(raw)
    profile = {'COMPONENT_OFFSET': 29*S, 'ARCHIVE_BYTES': len(raw), 'ARCHIVE_SHA256': digest(raw),
               'ELF_BYTES': len(elf), 'ELF_SHA256': digest(elf), 'ELF_TABLE_OFFSET': table_offset,
               'ELF_LOAD': (0, va, len(elf)), 'COUNT': len(files),
               'GAP_BYTES': len(raw) - sum(map(len, files.values()))}
    return bytes(elf), raw, files, profile


@pytest.fixture
def disc(tmp_path, monkeypatch, request):
    data = bytearray(100 * S)
    elf = b'\x7fELF\x01\x01\x01' + bytes(11) + b'\x08\x00' + bytes(32) + b'synthetic boot bytes'
    cnf = f'BOOT2 = {cd.BOOT_PROGRAM}\r\nVER = 1.00\r\n'.encode()
    sources = {
        'system/SYSTEM.CNF': (26, cnf), 'boot.elf': (27, elf),
        'system/MODULES/IOPRP.IMG': (28, b'iop' * 9), 'assets/RPK.BIN': (29, b'archive' * 14000),
        'audio/voice/V0000.AFS': (80, b'voice'), 'audio/STREAM/MUSIC.AFS': (81, b'music'),
        'movies/OPENING.SFD': (82, b'movie'),
    }
    stream_name, movie_sector = 'MUSIC.AFS', 82
    variant = getattr(request, 'param', None)
    if variant in ('split-stream', 'split-both'):
        archive, tracks, complement = invented_stream()
        stream_name, movie_sector = 'STREAM.AFS', 94
        del sources['audio/STREAM/MUSIC.AFS']
        sources['audio/STREAM/STREAM.AFS'] = (81, archive)
        sources['movies/OPENING.SFD'] = (movie_sector, b'movie')
        for key, value in {'COMPONENT_OFFSET': 81 * S, 'ARCHIVE_BYTES': len(archive), 'ARCHIVE_SHA256': digest(archive),
                           'COUNT': len(tracks), 'COMPAT_BYTES': len(complement), 'COMPAT_SHA256': digest(complement)}.items():
            monkeypatch.setattr(cd.streams, key, value)
    if variant == 'split-both':
        elf, raw, _, profile = invented_rpk(elf)
        sources['boot.elf'] = (27, elf)
        sources[cd.rpk.COMPONENT_PATH] = (29, raw)
        for key, value in profile.items():
            monkeypatch.setattr(cd.rpk, key, value)
    for sector, content in sources.values():
        data[sector*S:sector*S + len(content)] = content
    data[15*S:15*S+4] = b'lead'
    data[-8:] = b'end-gap!'
    root = record(b'\0', 20, S, True)
    pvd = memoryview(data)[16*S:17*S]
    pvd[:7] = b'\x01CD001\x01'
    pvd[80:88] = dual(len(data)//S, 4)
    pvd[120:128] = dual(1, 2) * 2
    pvd[128:132] = dual(S, 2)
    pvd[156:156+len(root)] = root
    data[17*S:17*S+7] = b'\xffCD001\x01'

    def write_dir(sector, parent, *entries):
        content = record(b'\0', sector, S, True) + record(b'\1', parent, S, True) + b''.join(entries)
        data[sector*S:sector*S+len(content)] = content

    write_dir(20, 20, record('SYSTEM.CNF;1', 26, len(cnf)), record('SLPS_256.04;1', 27, len(elf)),
              record('RPK.BIN;1', 29, len(sources['assets/RPK.BIN'][1])),
              record('MODULES', 21, S, True), record('VPACK', 22, S, True),
              record('SOUND', 23, S, True), record('MOVIE', 24, S, True))
    write_dir(21, 20, record('IOPRP.IMG;1', 28, 27))
    write_dir(22, 20, record('V0000.AFS;1', 80, 5))
    write_dir(23, 20, record('STREAM', 25, S, True))
    write_dir(24, 20, record('OPENING.SFD;1', movie_sector, 5))
    write_dir(25, 23, record(stream_name + ';1', 81, len(sources['audio/STREAM/' + stream_name][1])))
    path = tmp_path / 'source.iso'
    path.write_bytes(data)
    monkeypatch.setattr(cd, 'ISO_BYTES', len(data))
    monkeypatch.setattr(cd, 'ISO_SHA256', digest(data))
    monkeypatch.setattr(cd, 'ELF_SHA256', digest(elf))
    rows = cd._disc_plan(lambda at,n: bytes(data[at:at+n]), len(data))
    index = ('AT1LAY01\n' + f'{len(data)}\t{digest(data)}\n' +
             ''.join(f'{r.offset}\t{r.size}\t{digest(data[r.offset:r.offset+r.size])}\t{r.path}\n' for r in rows))
    monkeypatch.setattr(cd, 'SOURCE_INDEX_SHA256', digest(index.encode('ascii')))
    # Cross chunk boundaries without a large fixture.
    monkeypatch.setattr(cd, 'CHUNK', 16 << 10)
    return path, data, sources


@pytest.mark.parametrize('disc', ['split-both'], indirect=True)
def test_stream_ranges_include_gaps_in_order_without_copying_them_into_members(disc, tmp_path, monkeypatch):
    # Exercise the byte projection without the Linux-only directory admission layer.
    _, image, sources = disc
    stream = cd.streams
    monkeypatch.setattr(stream, 'CHUNK_BYTES', 251)
    sector, archive = sources[stream.COMPONENT_PATH]
    assert (sector * S, len(archive), stream.COMPONENT_PATH) in cd._disc_plan(
        lambda at, n: image[at:at+n], len(image))
    _, tracks, gaps = invented_stream()
    logical = hashlib.sha256(b'prefix')
    compat, receipt = stream.unpack(lambda at, n: archive[at:at+n],
                                    lambda name: (tmp_path / name).open('xb'), logical)
    assert compat == gaps
    assert {name: (tmp_path / name).read_bytes() for name in tracks} == tracks
    assert logical.hexdigest() == digest(b'prefix' + archive)
    replay = hashlib.sha256(b'prefix')
    assert stream.InstalledStream(compat).verify(lambda name, n: (tmp_path / name).open('rb'), replay) == receipt
    assert replay.digest() == logical.digest()


@pytest.fixture(params=['components', 'rpk', 'stream'])
def install_bank(request, disc, tmp_path):
    iso, _, sources = disc
    if request.param == 'components':
        return request.param, lambda dest: cd.build_component_data(iso, dest), cd.validate_component_data_dir
    bank = cd.rpk if request.param == 'rpk' else cd.streams
    original = tmp_path / 'archive'
    original.write_bytes(sources[bank.COMPONENT_PATH][1])
    if request.param == 'rpk':
        boot = tmp_path / 'boot.elf'
        boot.write_bytes(sources['boot.elf'][1])
        return request.param, lambda dest: bank.install(original, boot, dest), lambda dest: bank.validate(dest, boot)
    return request.param, lambda dest: bank.install(original, dest), bank.validate


@pytest.mark.parametrize('disc', ['split-both'], indirect=True)
def test_installer_handles_directory_writeback(install_bank, tmp_path, monkeypatch):
    kind, install, validate = install_bank
    # Fail writeback for the directory containing a known leaf, not on
    # an arbitrary Nth syscall. Payload writes themselves succeed.
    leaf = {'components': 'IOPRP.IMG', 'rpk': 'file.lzr', 'stream': 'first.adx'}[kind]
    fsync = os.fsync

    def disk_error(fd):
        if stat.S_ISDIR(os.fstat(fd).st_mode) and leaf in os.listdir(fd):
            raise OSError(errno.EIO, 'directory writeback failed')
        fsync(fd)

    dest = tmp_path / 'installed'
    original_tree = set(tmp_path.iterdir())
    with monkeypatch.context() as m:
        m.setattr(os, 'fsync', disk_error)
        with pytest.raises(OSError) as exc:
            install(dest)
        assert exc.value.errno == errno.EIO
        assert set(tmp_path.iterdir()) == original_tree

    # A filesystem may support regular-file fsync, but not directory fsync.
    def unsupported(fd):
        if stat.S_ISDIR(os.fstat(fd).st_mode):
            raise OSError(errno.EINVAL, 'directory fsync unsupported')
        fsync(fd)

    monkeypatch.setattr(os, 'fsync', unsupported)
    assert install(dest) == validate(dest)


def test_parent_writeback_error_keeps_published_components(disc, tmp_path, monkeypatch):
    fsync = os.fsync
    parent = tmp_path.stat()

    def disk_error(fd):
        if os.path.samestat(parent, os.fstat(fd)):
            raise OSError(errno.EIO, 'cannot confirm publication')
        fsync(fd)

    monkeypatch.setattr(os, 'fsync', disk_error)
    source, _, _ = disc
    dest = tmp_path / 'installed'
    with pytest.raises(OSError) as exc:
        cd.build_component_data(source, dest)
    assert exc.value.errno == errno.EIO
    # Rename succeeded; deleting the valid install would lose data.
    cd.validate_component_data_dir(dest)


def test_streamed_build_is_deterministic_exact_and_offline(disc, tmp_path, monkeypatch):
    source, data, sources = disc
    before = source.stat().st_mtime_ns, digest(source.read_bytes())
    calls = []
    read_exact = cd.read_exact

    def bounded_read(stream, count):
        assert 0 < count <= cd.CHUNK
        calls.append(count)
        return read_exact(stream, count)

    monkeypatch.setattr(cd, 'read_exact', bounded_read)
    out = tmp_path / 'new components'
    result = cd.build_component_data(source, out)
    second = tmp_path / 'second installation'
    assert cd.build_component_data(source, second) == result
    assert calls and all(0 < size <= cd.CHUNK for size in calls)
    assert (source.stat().st_mtime_ns, digest(source.read_bytes())) == before
    source.unlink()
    assert cd.validate_component_data_dir(out) == result
    assert not (out / 'boot.elf').exists()
    elf = cd.program_image.restore(lambda path, limit: (out / path).read_bytes())
    assert elf == sources['boot.elf'][1] and result['elf_sha256'] == digest(elf)
    for row in result['files']:
        assert (out / row['path']).read_bytes() == (second / row['path']).read_bytes()
    for name, (_, payload) in sources.items():
        if name != 'boot.elf':
            assert (out / name).read_bytes() == payload
    layout = (out / 'disc.at1layout').read_bytes()
    header, identity, *rows = layout.decode('ascii').splitlines()
    assert header == 'AT1LAY01' and layout.endswith(b'\n') and b'\r' not in layout
    assert identity == f'{len(data)}\t{digest(data)}'
    cursor = 0
    gaps = []
    for row in rows:
        offset, size, sha, name = row.split('\t')
        payload = data[cursor:cursor+int(size)]
        assert int(offset) == cursor and sha == digest(payload)
        if name == 'boot.elf':
            assert payload == elf
        elif name in sources or cursor % S:
            assert (out / name).read_bytes() == payload
            if name not in sources:
                gaps.append(name)
        else:
            assert not (out / name).exists()
        cursor += len(payload)
    assert cursor == len(data)
    assert set(p['path'] for p in result['files']) == (sources.keys() - {'boot.elf'}) | {
        *gaps, 'system/memory.at1data', 'disc.at1layout', 'manifest.json'}
    logical = json.loads((out / 'manifest.json').read_bytes())['files']
    assert {'path': 'boot.elf', 'size': len(elf), 'sha256': digest(elf)} in logical
    assert not any(row['path'] in cd.program_image.PATHS for row in logical)
    assert not (out / 'disc.at1pak').exists() and not (out / 'disc.iso').exists()
    assert str(tmp_path).encode() not in (out / 'manifest.json').read_bytes()
    loose = out / 'assets/loose-resources'
    loose.mkdir()
    (loose / 'index.at1res').write_bytes(b'not disc contents')
    assert cd.validate_component_data_dir(out) == result
    (loose / 'index.at1res').unlink()
    loose.rmdir()
    loose.write_bytes(b'not a directory')
    with pytest.raises(ValueError, match='loose resource adjunct'):
        cd.validate_component_data_dir(out)
    loose.unlink()
    fonts = out / 'fonts.at1res'
    fonts.write_bytes(b'separately bound by resource exporter')
    assert cd.validate_component_data_dir(out) == result
    fonts.unlink()
    fonts.mkdir()
    with pytest.raises(ValueError, match='font adjunct'):
        cd.validate_component_data_dir(out)
    fonts.rmdir()
    try:
        fonts.symlink_to(out / cd.program_image.MEMORY)
    except (NotImplementedError, OSError):
        return  # Windows without symlink privileges: positive path still ran
    with pytest.raises(ValueError, match='font adjunct'):
        cd.validate_component_data_dir(out)


@pytest.mark.parametrize(('kind', 'message'), [
    ('interleave', 'interleav'), ('multi-extent', 'multi-extent'), ('overlap', 'overlap'),
    ('traversal', 'name'), ('wrong-endian', 'endian'), ('layer', 'volume'), ('boot', 'BOOT2'),
])
def test_structurally_invalid_disc_with_matching_hash_never_publishes(disc, tmp_path, monkeypatch, kind, message):
    source, data, _ = disc
    first = 20*S + 2 * len(record(b'\0', 20, S, True))
    if kind == 'interleave':
        data[first+26] = 1
    elif kind == 'multi-extent':
        data[first+25] = 128
    elif kind == 'overlap':
        # Give the independently named RPK its own valid record but a shared extent.
        rpk = data.index(b'RPK.BIN;1', first) - 33
        data[rpk+2:rpk+10] = dual(28, 4)
    elif kind == 'traversal':
        data[first+33:first+35] = b'..'
    elif kind == 'wrong-endian':
        data[first+9] ^= 1
    elif kind == 'layer':
        data[16*S+120:16*S+124] = dual(2, 2)
    else:
        data[26*S+8] = ord('x')
    source.write_bytes(data)
    monkeypatch.setattr(cd, 'ISO_SHA256', digest(data))
    out = tmp_path / 'components'
    with pytest.raises(ValueError, match=message):
        cd.build_component_data(source, out)
    assert set(tmp_path.iterdir()) == {source}


@pytest.mark.parametrize(('kind', 'error', 'message'), [
    ('logical-sha', ValueError, 'logical SHA'),
    ('elf', ValueError, 'actual boot ELF'),
    ('existing', ValueError, 'refusing overwrite'), ('publication-race', FileExistsError, 'File exists'),
    ('source-symlink', ValueError, 'symlink'), ('source-replaced', ValueError, 'source changed'),
])
def test_refuses_bad_source_or_publication_without_leaking_stage(disc, tmp_path, monkeypatch, kind, error, message):
    source, data, _ = disc
    out = tmp_path / 'components'
    if kind == 'logical-sha':
        data[-1] ^= 1
        source.write_bytes(data)
    elif kind == 'elf':
        data[27*S+52] ^= 1
        source.write_bytes(data)
        monkeypatch.setattr(cd, 'ISO_SHA256', digest(data))
    elif kind == 'existing':
        out.mkdir()
        (out / 'original').write_text('keep')
    elif kind == 'publication-race':
        import asset_filesystem
        rename = asset_filesystem.rename_new

        def appear(parent, old, new):
            out.mkdir()
            rename(parent, old, new)

        monkeypatch.setattr(asset_filesystem, 'rename_new', appear)
    elif kind == 'source-replaced':
        validate = cd._validate

        def replace_source(stage):
            result = validate(stage)
            replacement = tmp_path / 'replacement'
            replacement.write_bytes(data)
            replacement.replace(source)
            return result

        monkeypatch.setattr(cd, '_validate', replace_source)
    else:
        link = tmp_path / 'source-link.iso'
        link.symlink_to(source)
        source = link
    with pytest.raises(error, match=message):
        cd.build_component_data(source, out)
    assert not any(p.name.startswith('.at1-components-') for p in tmp_path.iterdir())
    if kind == 'existing':
        assert (out / 'original').read_text() == 'keep'
    elif kind == 'publication-race':
        assert list(out.iterdir()) == []
    else:
        assert not out.exists()


@pytest.mark.parametrize(('kind', 'message'), [
    ('extra', 'roster'), ('symlink', 'symlink'), ('boolean-size', 'manifest'),
    ('legacy-boot', 'roster'), ('program-tamper', 'reconstructed boot ELF'),
    ('duplicate-json', 'duplicate'), ('relabel', 'pinned retail file catalog'), ('layout-gap', 'coverage'),
    ('tamper-rebound', 'pinned retail file catalog'),
])
def test_offline_validator_rejects_noncanonical_or_tampered_tree(disc, tmp_path, kind, message):
    source, _, sources = disc
    out = tmp_path / 'components'
    cd.build_component_data(source, out)
    manifest_path = out / 'manifest.json'
    layout = out / 'disc.at1layout'
    manifest = json.loads(manifest_path.read_bytes())
    memory = out / cd.program_image.MEMORY
    if kind == 'extra':
        (out / 'assets/unlisted.bin').write_bytes(b'x')
    elif kind == 'legacy-boot':
        (out / 'boot.elf').write_bytes(sources['boot.elf'][1])
    elif kind == 'program-tamper':
        memory.write_bytes(memory.read_bytes()[:-1] + b'!')
    elif kind == 'symlink':
        memory.rename(tmp_path / 'outside.at1data')
        memory.symlink_to(tmp_path / 'outside.at1data')
    elif kind == 'duplicate-json':
        manifest_path.write_bytes(manifest_path.read_bytes().replace(b'"schema": 2', b'"schema": 2, "schema": 2'))
    elif kind == 'boolean-size':
        manifest['files'][0]['size'] = True
        manifest_path.write_text(json.dumps(manifest))
    else:
        raw = layout.read_bytes()
        if kind == 'relabel':
            (out / 'assets/RPK.BIN').rename(out / 'assets/WRONG.BIN')
            raw = raw.replace(b'assets/RPK.BIN', b'assets/WRONG.BIN')
            next(row for row in manifest['files'] if row['path'] == 'assets/RPK.BIN')['path'] = 'assets/WRONG.BIN'
        elif kind == 'layout-gap':
            raw = raw.replace(b'\n0\t', b'\n1\t', 1)
        else:
            path = out / 'assets/RPK.BIN'
            old = digest(path.read_bytes())
            path.write_bytes(b'X' + path.read_bytes()[1:])
            new = digest(path.read_bytes())
            raw = raw.replace(old.encode(), new.encode())
            next(row for row in manifest['files'] if row['path'] == 'assets/RPK.BIN')['sha256'] = new
        layout.write_bytes(raw)
        next(row for row in manifest['files'] if row['path'] == 'disc.at1layout').update(size=len(raw), sha256=digest(raw))
        manifest_path.write_text(json.dumps(manifest))
    with pytest.raises(ValueError, match=message):
        cd.validate_component_data_dir(out)


def _validate_cli(root, monkeypatch, capsys):
    monkeypatch.setattr(sys, 'argv', ['build_component_data.py', '--validate', str(root)])
    with pytest.raises(SystemExit) as result:
        cd.main()
    assert result.value.code == 1
    output = capsys.readouterr()
    assert not output.out
    return output.err


@pytest.mark.parametrize('disc', ['split-both'], indirect=True)
def test_validate_cli_points_out_installation_structure_problems(disc, tmp_path, monkeypatch, capsys):
    source, _, _ = disc
    out = tmp_path / 'game data'
    cd.build_component_data(source, out)
    # Cover missing STREAM.AFS too (before the roster, the old probe failed
    # here prematurely), wrong case, and an unsafe substitution for a file.
    (out / cd.streams.COMPONENT_PATH / "first.adx").unlink()
    (out / 'movies/OPENING.SFD').rename(out / 'movies/opening.sfd')
    module = out / 'system/MODULES/IOPRP.IMG'
    module.unlink()
    module.symlink_to(source)
    (out / 'assets/unrelated.dds').write_bytes(b'leave in place')
    error = _validate_cli(out, monkeypatch, capsys)
    assert 'missing' in error and repr(cd.streams.COMPONENT_PATH + '/first.adx') in error
    assert 'case' in error and "'movies/opening.sfd'" in error and "'movies/OPENING.SFD'" in error
    assert 'regular file' in error and "'system/MODULES/IOPRP.IMG'" in error
    assert 'unexpected' in error and "'assets/unrelated.dds'" in error
    assert str(out) in error and 'extract' in error and 'import' in error
    assert module.is_symlink() and (out / 'assets/unrelated.dds').read_bytes() == b'leave in place'


def test_validate_cli_reports_truncated_component_with_sizes(disc, tmp_path, monkeypatch, capsys):
    source, _, _ = disc
    out = tmp_path / 'game-data'
    cd.build_component_data(source, out)
    component = out / 'movies/OPENING.SFD'
    original = component.read_bytes()
    component.write_bytes(original[:1])
    error = _validate_cli(out, monkeypatch, capsys)
    assert "'movies/OPENING.SFD'" in error
    assert f'bytes: expected {len(original)}, found 1' in error
    assert component.read_bytes() == original[:1]


def test_validate_cli_bounds_the_number_of_installation_problems(disc, tmp_path, monkeypatch, capsys):
    source, _, _ = disc
    out = tmp_path / 'game-data'
    cd.build_component_data(source, out)
    extras = [out / f'unrelated-{i}.bin' for i in range(10)]
    for extra in extras:
        extra.touch()
    error = _validate_cli(out, monkeypatch, capsys)
    assert 0 < error.count('unexpected component') < len(extras)
    assert 'more' in error and all(extra.is_file() for extra in extras)


@pytest.mark.parametrize('disc', ['split-stream'], indirect=True)
def test_previous_soundtrack_gains_native_cue_catalog_without_reimport(disc, tmp_path):
    iso, _, _ = disc
    root = tmp_path / 'installed'
    cd.build_component_data(iso, root)
    iso.unlink()
    music = root / cd.streams.COMPONENT_PATH
    catalog = music / cd.streams.TRACK_CATALOG
    expected = catalog.read_bytes()
    tracks = {path: (path.stat().st_ino, path.stat().st_mtime_ns) for path in music.glob('*.adx')}
    catalog.unlink()
    assert cd.streams.upgrade_catalog(music) == cd.streams.upgrade_catalog(music)
    assert catalog.read_bytes() == expected
    assert all(identity == (p.stat().st_ino, p.stat().st_mtime_ns) for p, identity in tracks.items())
    assert cd.validate_component_data_dir(root)
