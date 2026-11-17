#!/usr/bin/env python3
"""Read-only source metadata and HD pack authoring; never exports original media."""
from __future__ import annotations
import argparse,hashlib,json,struct,sys
from pathlib import Path,PurePosixPath
from extract_native_audio_modules import PakReader,root_files,SECTOR,ISO_BYTES,ISO_SHA256,ELF_SHA256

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

def source_index(path):
    reader=PakReader(Path(path))
    try:
        if (reader.logical_bytes,reader.source_sha256)!=(ISO_BYTES,ISO_SHA256):raise ValueError('unsupported source image metadata')
        files=root_files(reader);off,size,isdir=files['SLPS_256.04']
        if isdir or size!=9974324:raise ValueError('unsupported embedded game executable')
        boot=reader.read(off,size);catalog=music_hall_catalog(boot)
        sound=directory(reader,files['SOUND']);stream=directory(reader,sound['STREAM']);base,size,isdir=stream['STREAM.AFS']
        if isdir or size<8:raise ValueError('invalid stream archive')
        head=reader.read(base,8);count=struct.unpack_from('<I',head,4)[0]
        if head[:4]!=b'AFS\0' or count!=121 or 8+count*8>size:raise ValueError('unsupported stream archive table')
        rows=[];end=8+count*8
        for member,(off,length) in enumerate(struct.iter_unpack('<II',reader.read(base+8,count*8))):
            if off<end or off>size or length>size-off or length<40:raise ValueError('overlapping/truncated stream member')
            first=reader.read(base+off,40);n=int.from_bytes(first[2:4],'big')+4
            if not 40<=n<=min(4096,length):raise ValueError('unsupported ADX header extent')
            rows.append(track_metadata(member,reader.read(base+off,n),length));end=off+length
        return {'format':'at1-music-source-index-v1','boot_verified':True,'accessed_blocks_crc_verified':True,'whole_disc_hash_recomputed':False,'live_playback_qualified':False,'music_hall_catalog':catalog,'tracks':rows}
    finally:reader.close()

def template(index,member,name,source_begin=None):
    if not isinstance(name,str) or not name or len(name.encode('utf-8'))>2048 or any(ord(c)<32 for c in name) or '\\' in name or ':' in name or PurePosixPath(name).is_absolute() or '..' in PurePosixPath(name).parts or PurePosixPath(name).suffix.lower() not in ('.wav','.flac'):raise ValueError('file must be a relative WAV/FLAC path inside the pack; no parent traversal')
    tracks={r['member']:r for r in index['tracks']}
    if member not in tracks:raise ValueError('unknown member')
    r=tracks[member]
    if not r['loop_geometry_supported']:raise ValueError('this source loop is not supported by the experimental source-bound loop path')
    loop=r['loop'];points=f"{loop['begin']} {loop['end']}" if loop else '- -'
    version=1;window='';note=''
    if source_begin is not None:
        if type(source_begin) is not int or not 0<=source_begin<=(1<<64)-1-r['frames']:raise ValueError('source begin must be an unsigned frame offset with a representable full source window')
        version=2;window=f" {source_begin} {source_begin+r['frames']}"
        note=f"# Physical file window [{source_begin}, {source_begin+r['frames']}); loop points below stay relative to that window.\n"
    return f"AT1_LOSSLESS_MUSIC_V{version}\n# Stereo 48000 Hz; exactly {r['frames']} logical frames, including any post-loop tail.\n# PCM16 or PCM24 converted to mixer16. Loops remain default off.\n{note}0 {member} {json.dumps(name,ensure_ascii=False)} {points}{window}\n"


def check_report(index,report):
    if not isinstance(report,dict) or report.get('format')!='at1-music-pack-check-v1' or report.get('valid') is not True or not isinstance(report.get('tracks'),list) or not report['tracks'] or len(report['tracks'])>4096:raise ValueError('expected valid native --check-music-pack JSON report with tracks')
    source={(r['archive'],r['member']):r for r in index['tracks']};seen=set();results=[]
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
        results.append({'archive':key[0],'member':key[1],'metadata_matches':not errors,'errors':errors,'requires_loop_opt_in':bool(s and s['loop'])})
    return {'format':'at1-music-source-check-v1','metadata_matches':all(r['metadata_matches'] for r in results),'reported_pcm_fully_verified':report.get('pcm_fully_verified') is True,'live_playback_qualified':False,'tracks':results}

def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--disc',required=True,type=Path);p.add_argument('--check',type=Path,help='JSON emitted by native --check-music-pack[-deep]');p.add_argument('--member',type=int);p.add_argument('--hall-entry',type=int,help='1-based original Music Hall catalog entry, NOT the visible unlocked row');p.add_argument('--file',help='relative pack WAV/FLAC name for one-row manifest template')
    p.add_argument('--source-begin',type=int,help='explicit physical PCM frame offset in the HD file; creates a V2 window of exact original length')
    a=p.parse_args(argv)
    try:
        if a.member is not None and a.hall_entry is not None:raise ValueError('choose --member or --hall-entry, not both')
        selected=a.member is not None or a.hall_entry is not None
        if selected!=(a.file is not None) or a.check and selected:raise ValueError('use --member/--hall-entry and --file together, or --check')
        if a.source_begin is not None and not selected:raise ValueError('--source-begin requires --member/--hall-entry and --file')
        index=source_index(a.disc)
        if selected:
            member=hall_member(index,a.hall_entry) if a.hall_entry is not None else a.member
            sys.stdout.write(template(index,member,a.file,a.source_begin));return 0
        if a.check:
            with a.check.open('rb') as f:data=f.read((1<<20)+1)
            if len(data)>1<<20:raise ValueError('report exceeds 1 MiB')
            result=check_report(index,json.loads(data));print(json.dumps(result,ensure_ascii=False));return 0 if result['metadata_matches'] else 3
        print(json.dumps(index,ensure_ascii=False));return 0
    except (ValueError,KeyError,OSError,UnicodeError,struct.error) as e:
        print(f'music source check failed: {e}',file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
