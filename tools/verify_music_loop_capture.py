#!/usr/bin/env python3
"""Read-only bounded loop witness analysis. Never enables replacement or playback."""
import argparse
import json
from pathlib import Path

BOOT = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
OFFSETS = {'h':[2,108,76,80,140,144,196], 't':[44,48,52,60,64,68,72,76],
           'd':[24,32,40,44,48,52,72,76,104,112,136,140,144,148,36,38,20,16,80,84,12],
           'j':[12,20,16,28,32,36]}
HEADER, PRE, POST = 0x3a1608, 0x399688, 0x3a1d44
INTRO, INTRO_DONE, REPEAT, RESTORED, WRAPPED = 0x3aa980, 0x3aaa08, 0x3aaa38, 0x3aaba0, 0x3aabb0
PCS = {HEADER,PRE,POST,INTRO,INTRO_DONE,REPEAT,RESTORED,WRAPPED,0x3aa378,0x3a7968,0}

def integer(value, bits=64):
    if type(value) is not int or not 0 <= value < (1 << bits):
        raise ValueError('expected bounded unsigned integer')
    return value

def unique(pairs):
    result={}
    for key,value in pairs:
        if key in result: raise ValueError('duplicate JSON key')
        result[key]=value
    return result

def validate(data):
    if not isinstance(data,dict) or data.get('format')!='at1-loop-capture-v1' or data.get('boot_elf_sha256')!=BOOT:
        raise ValueError('unsupported capture format/boot profile')
    if data.get('field_offsets')!=OFFSETS: raise ValueError('unknown scalar layout')
    for key in ('observed','dropped','evicted_samples'): integer(data[key])
    rows=data['records']
    if not isinstance(rows,list) or len(rows)>256: raise ValueError('record capacity exceeded')
    previous=0
    for row in rows:
        if not isinstance(row,dict): raise ValueError('record is not an object')
        for key in ('sequence','generation','saved_history_hash','current_history_hash'): integer(row[key])
        if not previous < row['sequence'] <= data['observed']: raise ValueError('nonmonotonic sequence')
        previous=row['sequence']
        for key in ('pc','reason','archive','member'): integer(row[key],32)
        if row['pc'] not in PCS or row['reason'] not in range(6): raise ValueError('unknown event')
        if not isinstance(row['owners'],list) or len(row['owners'])!=4: raise ValueError('owner geometry')
        for value in row['owners']: integer(value,32)
        if row['reason'] in (0,5):
            for pointer,size in zip(row['owners'],(200,168,260,60)):
                if not pointer or pointer%4 or pointer>(32<<20)-size: raise ValueError('snapshot owner outside RAM')
            spans=list(zip(row['owners'],(200,168,260,60)))
            if any(a < b+bn and b < a+an for i,(a,an) in enumerate(spans) for b,bn in spans[i+1:]):
                raise ValueError('aliased snapshot owners')
        for key,offsets in OFFSETS.items():
            if not isinstance(row[key],list) or len(row[key])!=len(offsets): raise ValueError('scalar geometry')
            for value in row[key]: integer(value,32)
        header=row.get('header',{'bytes':0,'version':0,'hash':0})
        if not isinstance(header,dict): raise ValueError('header geometry')
        integer(header['bytes'],32);integer(header['version'],32);integer(header['hash'])
        if header['bytes']>4096: raise ValueError('header capacity')
        shadow=row.get('shadow_mapping')
        if shadow is not None:
            if not isinstance(shadow,dict) or shadow.get('replacement_allowed') is not False: raise ValueError('invalid shadow mapping policy')
            for key in ('state','source_frame','frames'): integer(shadow[key],32)
            if shadow['state']>6 or shadow['frames']>8192 or shadow['frames']%32: raise ValueError('invalid shadow mapping geometry')

    return data

def fields(row,group): return dict(zip(OFFSETS[group],row[group]))

def analyze(data):
    validate(data)
    groups={};epoch=0
    for row in data['records']:
        if row['reason']==3: epoch+=1;continue
        if row['generation']: groups.setdefault((epoch,row['generation']),[]).append(row)
    reports=[]
    for (epoch,generation),rows in groups.items():
        snapshots=[r for r in rows if r['reason'] in (0,5)]
        headers=[r for r in snapshots if r['pc']==HEADER]
        result={'epoch':epoch,'generation':generation,'status':'insufficient','wraps':0,
                'publication_pairs':0,'issues':[]}
        reports.append(result)
        shadows=[r['shadow_mapping'] for r in snapshots if 'shadow_mapping' in r]
        result['shadow_mapping']={'present':bool(shadows),'candidate_blocks':sum(bool(s['frames']) for s in shadows),
                                  'rejected':any(s['state']==6 for s in shadows),'replacement_allowed':False}
        if result['shadow_mapping']['rejected']: result['issues'].append('runtime shadow mapper rejected this generation')

        if len(headers)!=1: result['issues'].append('exactly one retained header witness required');continue
        head=headers[0];result.update(archive=head['archive'],member=head['member'])
        if any((r['archive'],r['member'],r['owners'])!=(head['archive'],head['member'],head['owners']) for r in snapshots):
            result['status']='inconsistent';result['issues'].append('identity/ownership drift');continue
        d=fields(head,'d');start,end,start_byte,end_byte=d[40],d[48],d[44],d[52]
        result.update(loop_start=start,loop_end=end,total_frames=d[24])
        header=head.get('header',{})
        if header.get('version') not in (3,4) or header.get('bytes',0)<(48 if header.get('version')==3 else 60) or not header.get('hash'):
            result['issues'].append('header version/length/hash witness missing');continue
        if head['archive']!=0 or d[36]!=1 or (d[20],d[16],d[80],d[84])!=(48000,32,2,18) or d[12]!=0x12020403:
            result['issues'].append('outside qualified music ADX geometry');continue
        if not (0<start<end<=d[24]) or start%32 or end%32:
            result['issues'].append('sub-block/invalid endpoints require separate qualification');continue
        if (start_byte,end_byte)!=(header['bytes']+start//32*36,header['bytes']+end//32*36):
            result['status']='inconsistent';result['issues'].append('encoded/sample endpoint mismatch');continue
        length=end-start;intro=None;saved=None;repeat=None;restored=None;pending=None;bad=False
        def issue(text):
            nonlocal bad
            bad=True;result['issues'].append(text)
        def segment(row):
            t=fields(row,'t')
            return (t[52],t[60],t[64],t[68])==(start,length,0,start_byte)
        for row in snapshots:
            pc=row['pc'];t=fields(row,'t');h=fields(row,'h');now=fields(row,'d')
            if pc==INTRO:
                if (t[52],t[60],t[64])!=(start,start,start): issue('intro boundary counters disagree')
                intro=row
            elif pc==INTRO_DONE:
                if intro is None: result['issues'].append('intro entry missing');continue
                if not segment(row) or row['saved_history_hash']!=intro['current_history_hash'] or row['current_history_hash']!=row['saved_history_hash']:
                    issue('intro history snapshot/segment reset mismatch')
                else: saved=row['saved_history_hash']
            elif pc==REPEAT:
                repeat=row;restored=None
                if (t[52],t[60],t[64],t[68])!=(end,length,length,end_byte): issue('loop boundary counters disagree')
            elif pc==RESTORED:
                if repeat is None: result['issues'].append('repeat entry missing');continue
                if saved is None: result['issues'].append('intro saved history missing');continue
                if not segment(row) or row['saved_history_hash']!=saved or row['current_history_hash']!=saved or h[76]!=fields(repeat,'h')[76]:
                    issue('restored history/segment/loop count mismatch')
                else: restored=row
            elif pc==WRAPPED:
                # This label also serves loop-disabled exits. It alone is not a wrap.
                if restored is None: result['issues'].append('exit without post-history witness (not counted as a wrap)');continue
                old=fields(restored,'h')[76]
                if old==0xffffffff or h[76]!=old+1 or not segment(row): issue('loop count increment mismatch')
                else: result['wraps']+=1
                restored=repeat=None
            elif pc==PRE:
                pending=row
                if saved is not None and (t[72],t[76])!=(REPEAT,head['owners'][0]): issue('repeat callback ownership mismatch')
            elif pc==POST and pending is not None:
                before=fields(pending,'t');decoded=fields(pending,'d');job=fields(pending,'j');frames=job[16]//2*32
                if job[16]&1 or not frames or job[12]!=3: issue('completed job geometry mismatch')
                elif (t[44],t[52],t[64])!=(before[44]+frames,before[52]+frames,before[64]+frames): issue('decoded/publication frame cadence mismatch')
                elif (t[48],t[68])!=(before[48]+job[16]*18,before[68]+job[16]*18): issue('encoded publication cadence mismatch')
                elif now[136]!=decoded[136]+frames: issue('decoded cumulative counter mismatch')
                else: result['publication_pairs']+=1
                pending=None
        if data['dropped']: result['issues'].append('reserved/control evidence was lost')
        if any(r['reason'] in (1,4) for r in rows): result['issues'].append('invalid/capacity owner witness')
        if bad: result['status']='inconsistent'
        elif saved is not None and result['wraps']>=2 and result['publication_pairs'] and not result['issues']:
            result['status']='consistent_witness'
    return {'format':'at1-loop-witness-report-v1','live_capture_assumed':False,
            'replacement_enabled':False,'playback_qualified':False,
            'observed':data['observed'],'dropped':data['dropped'],'evicted_samples':data['evicted_samples'],
            'tracks':reports,
            'note':'Consistent metadata is not listening/A-B proof or permission to enable loop replacement.'}

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('capture',type=Path)
    args=parser.parse_args()
    try:
        with args.capture.open('rb') as stream: raw=stream.read(2*1024*1024+1)
        if len(raw)>2*1024*1024: raise ValueError('capture exceeds 2 MiB')
        data=json.loads(raw,object_pairs_hook=unique)
        print(json.dumps(analyze(data),indent=2));return 0
    except (OSError,ValueError,KeyError,TypeError,RecursionError) as error:
        parser.exit(2,'Invalid capture: '+str(error)+'\n')
if __name__=='__main__':raise SystemExit(main())
