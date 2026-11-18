#!/usr/bin/env python3
"""Read-only source metadata and HD pack authoring; never exports original media."""
from __future__ import annotations
import argparse,hashlib,json,struct,sys
from pathlib import Path,PurePosixPath
from extract_native_audio_modules import PakReader,root_files,SECTOR,ISO_BYTES,ISO_SHA256,ELF_SHA256
import install_stream_audio as stream_audio

def directory(reader,extent):
    off,size,isdir=extent
    if not isdir or not 34<=size<=16<<20:raise ValueError('invalid stream directory')
    data=reader.read(off,size);result={};at=0
    while at<len(data):
        n=data[at]
        if not n:at=(at//SECTOR+1)*SECTOR;continue
        if n<34 or at+n>len(data):raise ValueError('invalid directory record')
        r=data[at:at+n];ln=r[32]
        if 33+ln>n or r[25]&128:raise ValueError('unsupported directory record')
        name=r[33:33+ln].split(b';')[0]
        if name not in (b'\0',b'\1'):
            name=name.decode('ascii').upper();offset=struct.unpack_from('<I',r,2)[0]*SECTOR;length=struct.unpack_from('<I',r,10)[0]
            if name in result or offset>reader.logical_bytes or length>reader.logical_bytes-offset:raise ValueError('invalid member extent')
            result[name]=(offset,length,bool(r[25]&2))
        at+=n
    return result

def track_metadata(member,h,length):
    if len(h)<40 or h[:2]!=b'\x80\0' or h[4:8]!=bytes([3,18,4,2]) or h[18:20]!=b'\x04\0':raise ValueError('unsupported ADX profile')
    be=lambda a,b:int.from_bytes(h[a:b],'big')
    n=be(2,4)+4;frames=be(12,16)
    if n!=len(h) or n>4096 or not frames or be(8,12)!=48000 or be(16,18)!=500 or h[-6:]!=b'(c)CRI':raise ValueError('invalid ADX header')
    if n+((frames+31)//32)*36>length:raise ValueError('truncated ADX payload')
    loop=None
    if n>=60:
        flag=be(34,36)
        if flag not in (0,1):raise ValueError('unsupported loop flag')
        if flag:
            start,end=be(40,44),be(48,52);sb,eb=be(44,48),be(52,56)
            if not 0<=start<end<=frames or not n<=sb<eb<=length:raise ValueError('invalid loop bounds')
            loop={'begin':start,'end':end}
    aligned=not loop or (loop['begin']>0 and not loop['begin']%32)
    if loop and aligned and (sb!=n+loop['begin']//32*36 or eb!=n+(loop['end']+31)//32*36):raise ValueError('loop byte/frame disagreement')
    return {'archive':0,'member':member,'sample_rate':48000,'channels':2,'frames':frames,'loop':loop,'header_bytes':n,'initial_history_nonzero':any(h[24:32]),'loop_geometry_supported':bool(aligned),'requires_loop_opt_in':bool(loop)}

def music_hall_catalog(boot):
    """Canonical 1-based catalog entry, NOT the compacted visible/unlocked row."""
    if hashlib.sha256(boot).hexdigest()!=ELF_SHA256:raise ValueError('unsupported catalog executable')
    ph=struct.unpack_from('<I',boot,28)[0];width,count=struct.unpack_from('<HH',boot,42)
    data=None
    for i in range(count):
        typ,off,va,_,size,*_=struct.unpack_from('<8I',boot,ph+i*width)
        if typ==1 and va<=0x8963d0 and 0x8963d0+99*16<=va+size:
            data=boot[off+0x8963d0-va:off+0x8963d0-va+99*16];break
    if data is None or len(data)!=99*16:raise ValueError('missing Music Hall catalog')
    members=[struct.unpack_from('<i',data,i*16+4)[0] for i in range(99)]
    if len(set(members))!=99 or not all(0<=m<121 for m in members):raise ValueError('unsupported Music Hall identity table')
    return [{'catalog_entry':i+1,'archive':0,'member':member} for i,member in enumerate(members)]

def hall_member(index,entry):
    if type(entry) is not int or not 1<=entry<=99:raise ValueError('Music Hall catalog entry must be 1..99, not the visible unlocked row')
    rows=[r for r in index.get('music_hall_catalog',[]) if r['catalog_entry']==entry]
    if len(rows)!=1:raise ValueError('Music Hall catalog entry unavailable')
    return rows[0]['member']

def file_read(stream, offset, size):
    stream.seek(offset)
    return stream_audio.exact(stream, size)


def archive_members(read):
    """Authenticate the logical AFS' compact metadata without reading PCM payloads."""
    first = read(0, stream_audio.SECTOR)
    extents, _, _ = stream_audio.header_info(first)
    complement = bytearray(first)
    cursor = len(first)
    for offset, length in extents:
        if offset > cursor:
            complement.extend(read(cursor, offset - cursor))
        cursor = offset + length
    complement.extend(read(cursor, stream_audio.ARCHIVE_BYTES - cursor))
    return stream_audio.from_complement(bytes(complement))


def cue_metadata(member, name, length, read):
    first = read(0, 40)
    header_size = int.from_bytes(first[2:4], 'big') + 4
    if not 40 <= header_size <= min(4096, length):
        raise ValueError(f'unsupported ADX header extent for {name}')
    header = first if header_size == 40 else read(0, header_size)
    return track_metadata(member, header, length) | {'cue': name}


def archive_tracks(read):
    return [cue_metadata(member, name, length, lambda at, size: read(offset + at, size))
            for member, (offset, length, name) in enumerate(archive_members(read))]


def index_report(catalog, rows, source, crc_verified):
    return {'format': 'at1-music-source-index-v1', 'input': source, 'boot_verified': True,
            'archive_table_verified': True, 'accessed_blocks_crc_verified': crc_verified,
            'whole_disc_hash_recomputed': False, 'live_playback_qualified': False,
            'music_hall_catalog': catalog, 'tracks': rows}


def source_index(path):
    reader = PakReader(Path(path))
    try:
        if (reader.logical_bytes, reader.source_sha256) != (ISO_BYTES, ISO_SHA256):
            raise ValueError('unsupported source image metadata')
        files = root_files(reader)
        off, size, isdir = files['SLPS_256.04']
        if isdir or size != 9974324:
            raise ValueError('unsupported embedded game executable')
        catalog = music_hall_catalog(reader.read(off, size))
        sound = directory(reader, files['SOUND'])
        stream = directory(reader, sound['STREAM'])
        base, size, isdir = stream['STREAM.AFS']
        if isdir or size != stream_audio.ARCHIVE_BYTES:
            raise ValueError('invalid stream archive extent')
        rows = archive_tracks(lambda at, length: reader.read(base + at, length))
        return index_report(catalog, rows, 'disc-at1pak', True)
    finally:
        reader.close()


def installed_source_index(root):
    """Read the installed boot ELF and named split tracks or original component AFS."""
    root = Path(root)
    with (root / 'boot.elf').open('rb') as boot:
        data = boot.read(9974325)
    if len(data) != 9974324:
        raise ValueError('unsupported installed boot executable')
    catalog = music_hall_catalog(data)
    archive = root / stream_audio.COMPONENT_PATH
    if archive.is_dir():
        with (archive / stream_audio.COMPAT_FILE).open('rb') as layout:
            members = stream_audio.from_complement(layout.read(stream_audio.COMPAT_BYTES + 1))
        rows = []
        for member, (_, length, name) in enumerate(members):
            path = archive / name
            if not path.is_file() or path.stat().st_size != length:
                raise ValueError(f'missing or incorrectly sized installed cue {name}')
            with path.open('rb') as track:
                rows.append(cue_metadata(member, name, length,
                                         lambda offset, size: file_read(track, offset, size)))
        return index_report(catalog, rows, 'installed-split', False)
    with archive.open('rb') as stream:
        if stream.seek(0, 2) != stream_audio.ARCHIVE_BYTES:
            raise ValueError('unsupported installed STREAM.AFS size')
        rows = archive_tracks(lambda offset, size: file_read(stream, offset, size))
    return index_report(catalog, rows, 'installed-archive', False)


def cue_member(index, name):
    stem = name.casefold()
    if stem.endswith('.adx'):
        stem = stem[:-4]
    for track in index['tracks']:
        if Path(track['cue']).stem.casefold() == stem:
            return track['member']
    raise ValueError(f'unknown original cue {name!r}; see the indexed cue names')


def manifest_header(version):
    policy = ('Source-bound loop replacement is enabled for this pack.'
              if version == 3 else 'Source-bound loop replacement is disabled by default.')
    return f"AT1_LOSSLESS_MUSIC_V{version}\n# PCM16 or PCM24, stereo 48000 Hz. {policy}\n"


def manifest_row(track, name, version, source_begin=None):
    if not isinstance(name, str):
        raise ValueError('replacement path must be a UTF-8 filename')
    path = PurePosixPath(name)
    if (not name or len(name.encode('utf-8')) > 2048 or any(ord(c) < 32 for c in name)
            or '\\' in name or ':' in name or path.is_absolute() or '..' in path.parts
            or path.suffix.lower() not in ('.wav', '.flac')):
        raise ValueError('file must be a relative WAV/FLAC path inside the pack; no parent traversal')
    if not track['loop_geometry_supported']:
        raise ValueError('this source loop is not supported by the source-bound loop path')
    loop = track['loop']
    points = f"{loop['begin']} {loop['end']}" if loop else '- -'
    frames = track['frames']
    note = f"# {track.get('cue', 'ADX source')}: exactly {frames} logical frames, including any post-loop tail.\n"
    window = ' - -' if version >= 2 else ''
    if source_begin is not None:
        if type(source_begin) is not int or not 0 <= source_begin <= (1 << 64) - 1 - frames:
            raise ValueError('source begin must be an unsigned frame offset with a representable full source window')
        source_end = source_begin + frames
        window = f" {source_begin} {source_end}"
        note += f"# Physical file window [{source_begin}, {source_end}); loop points stay relative to that window.\n"
    return f"{note}0 {track['member']} {json.dumps(name, ensure_ascii=False)} {points}{window}\n"


def template(index, member, name, source_begin=None, *, enable_loops=False):
    tracks = {row['member']: row for row in index['tracks']}
    if member not in tracks:
        raise ValueError('unknown member')
    version = 3 if enable_loops else (2 if source_begin is not None else 1)
    return manifest_header(version) + manifest_row(tracks[member], name, version, source_begin)


def named_pack(index, directory, *, enable_loops=False):
    """Map each supplied WAV/FLAC basename to the exact verified ADX cue."""
    tracks = {row['member']: row for row in index['tracks']}
    files = {}
    root = directory.resolve()
    for path in sorted(root.iterdir()):
        if path.suffix.lower() not in ('.wav', '.flac'):
            continue
        if not path.is_file() or path.resolve().parent != root:
            raise ValueError(f'replacement must be a regular file within the pack: {path.name}')
        member = cue_member(index, path.stem)
        if member in files:
            raise ValueError(f"multiple files match original cue {tracks[member]['cue']}")
        files[member] = path.name
    if not files:
        raise ValueError('pack contains no named WAV or FLAC files')
    version = 3 if enable_loops else 1
    return manifest_header(version) + ''.join(manifest_row(tracks[member], files[member], version)
                                               for member in sorted(files))


def check_report(index,report):
    if not isinstance(report,dict) or report.get('format')!='at1-music-pack-check-v1' or report.get('valid') is not True or not isinstance(report.get('tracks'),list) or not report['tracks'] or len(report['tracks'])>4096:raise ValueError('expected valid native --check-music-pack JSON report with tracks')
    source={(r['archive'],r['member']):r for r in index['tracks']};seen=set();results=[]
    source_bound_loops = report.get('source_bound_loops_enabled') is True
    for r in report['tracks']:
        if not isinstance(r,dict) or any(type(r.get(k)) is not int for k in ('archive','member','frames','sample_rate','channels')):raise ValueError('invalid report track')
        key=(r['archive'],r['member'])
        if key in seen:raise ValueError('duplicate report identity')
        seen.add(key);s=source.get(key);errors=[]
        loop=r.get('loop')
        if loop is not None and (not isinstance(loop,dict) or set(loop)!= {'begin','end'} or any(type(loop[k]) is not int for k in loop)):raise ValueError('invalid report loop')
        if not s:errors.append('unknown_source_identity')
        else:
            for k in ('frames','sample_rate','channels','loop'):
                if r.get(k)!=s[k]:errors.append(k+'_mismatch')
            if not s['loop_geometry_supported']:errors.append('unsupported_source_loop_geometry')
        results.append({'archive':key[0],'member':key[1],'cue':s.get('cue') if s else None,
                        'metadata_matches':not errors,'errors':errors,
                        'requires_loop_opt_in':bool(s and s['loop'] and not source_bound_loops)})
    return {'format':'at1-music-source-check-v1','metadata_matches':all(r['metadata_matches'] for r in results),
            'reported_pcm_fully_verified':report.get('pcm_fully_verified') is True,
            'source_bound_loops_enabled':source_bound_loops,'live_playback_qualified':False,'tracks':results}

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument('--disc', type=Path, help='original imported disc.at1pak')
    inputs.add_argument('--game-data', type=Path, help='installed PLAYER game-data directory')
    operation = parser.add_mutually_exclusive_group()
    operation.add_argument('--check', type=Path, help='JSON emitted by native --check-music-pack[-deep]')
    operation.add_argument('--member', type=int)
    operation.add_argument('--hall-entry', type=int, help='1-based original catalog entry, distinct from a visible unlocked row')
    operation.add_argument('--cue', help='original installed ADX filename or basename')
    operation.add_argument('--pack-dir', type=Path, help='folder of WAV/FLAC replacements named after their ADX cues')
    parser.add_argument('--file', help='relative pack WAV/FLAC name for a one-row manifest')
    parser.add_argument('--source-begin', type=int, help='physical PCM frame offset for an exact source window')
    parser.add_argument('--enable-loops', action='store_true', help='write a V3 manifest that opts in to source-bound loops')
    args = parser.parse_args(argv)
    try:
        selected = args.member is not None or args.hall_entry is not None or args.cue is not None
        if selected != (args.file is not None):
            raise ValueError('use --member/--hall-entry/--cue and --file together')
        if args.source_begin is not None and not selected:
            raise ValueError('--source-begin requires --member/--hall-entry or --cue with --file')
        if args.enable_loops and not (selected or args.pack_dir is not None):
            raise ValueError('--enable-loops requires a manifest authoring operation')
        index = installed_source_index(args.game_data) if args.game_data else source_index(args.disc)
        if selected:
            member = args.member
            if args.hall_entry is not None:
                member = hall_member(index, args.hall_entry)
            if args.cue is not None:
                member = cue_member(index, args.cue)
            sys.stdout.write(template(index, member, args.file, args.source_begin,
                                      enable_loops=args.enable_loops))
            return 0
        if args.pack_dir is not None:
            sys.stdout.write(named_pack(index, args.pack_dir, enable_loops=args.enable_loops))
            return 0
        if args.check:
            with args.check.open('rb') as file:
                data = file.read((1 << 20) + 1)
            if len(data) > 1 << 20:
                raise ValueError('report exceeds 1 MiB')
            result = check_report(index, json.loads(data))
            print(json.dumps(result, ensure_ascii=False))
            return 0 if result['metadata_matches'] else 3
        print(json.dumps(index, ensure_ascii=False))
        return 0
    except (ValueError, KeyError, OSError, UnicodeError, struct.error) as error:
        print(f'music source check failed: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
