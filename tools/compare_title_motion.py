#!/usr/bin/env python3
"""Compare matched title animation drawables from the same player executable."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
from zipfile import ZIP_DEFLATED, ZipFile

from PIL import Image, ImageChops


def resident_title_uploads(log, content_misses):
    rows = re.findall(r'^\[native-title-io\] material=(\d+) host_uploads=(\d+) resident_fills=(\d+) resident_reads=(\d+)$', log, re.M)
    material = [dict(zip(('id','host_uploads','resident_fills','resident_reads'),map(int,row))) for row in rows]
    if (not 1 <= content_misses <= 16 or len(material) != content_misses or
            len({row['id'] for row in material}) != len(material) or
            any(row['host_uploads'] != 1 or row['resident_fills'] != 1 for row in material) or
            not any(row['resident_reads'] for row in material)):
        raise ValueError('title cache witness missing or pixels uploaded repeatedly')
    return material


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    parser.add_argument('current', type=Path)
    parser.add_argument('--first', type=int, required=True)
    parser.add_argument('--last', type=int, required=True)
    parser.add_argument('--step', type=int, default=1, help='capture interval in EE refreshes')
    parser.add_argument('--output', type=Path, required=True)
    opt = parser.parse_args()
    if not 1 <= opt.first <= opt.last or opt.last - opt.first < 29:
        parser.error('include at least one 30-refresh title animation cycle')
    if opt.step < 1 or (opt.last - opt.first) % opt.step:
        parser.error('step must be positive and land on the last refresh')
    requested = range(opt.first, opt.last+1, opt.step)
    if not 24 <= len(requested) <= 64:
        parser.error('request 24–64 samples within the native capture budget')
    crops = {'left': (250, 550, 780, 780), 'right': (1210, 750, 1665, 970),
             'logo': (565, 330, 1355, 850)}
    images = [[{} for _ in crops] for _ in range(2)]
    with ZipFile(opt.original) as original, ZipFile(opt.current) as current:
        pair = (original,current)
        raw = [json.loads(z.read('public-probe.json')) for z in pair]
        old, new = (z.read('native.log').decode(errors='replace') for z in pair)
        if 'QA uses the original strip producer' not in old or 'QA uses the original strip producer' in new:
            raise ValueError('missing original-only bypass evidence')
        counts = re.search(r'\[native-title\] admitted_one=(\d+) admitted_two=(\d+) admitted_direct=(\d+) layers=(\d+) content_hits=(\d+) content_misses=(\d+)', new)
        if not counts or int(counts[2]) < len(requested):
            raise ValueError('current run did not render sufficiently many whole-layer frames')
        if raw[0]['launcher_sha256'] != raw[1]['launcher_sha256'] or any(j['private_launch']['child_exit_code'] != 0 for j in raw):
            raise ValueError('comparison requires same executable and normal game exit on both runs')
        targets = [{v['source_frame']:v for v in j['presented_frames']} for j in raw]
        report = {'launcher_sha256':raw[0]['launcher_sha256'], 'admissions':list(map(int,counts.groups())),
                  'resident_title_uploads': resident_title_uploads(new, int(counts[6])),
                  'range':[opt.first,opt.last], 'step':opt.step, 'requested':len(requested),
                  'frames':[], 'missing':[], 'crops':crops,
                  'scope':'exact live EE samples, not physical scanout; crops 1:1, no resampling'}
        for n in requested:
            if any(n not in records for records in targets):
                report['missing'].append(n)
                continue
            displays = []
            for i,(z,r) in enumerate(zip(pair,targets)):
                v = r[n]
                if v['size'] != [1920,1080] or v['viewport'] != [240,0,1440,1080]:
                    raise ValueError(f'unmatched drawable/viewport at {n}: {v}')
                with Image.open(io.BytesIO(z.read(v['file']))) as im:
                    displays.append(im.convert('RGB'))
                for named,box in zip(images[i],crops.values()):
                    named[n]=displays[-1].crop(box)
            d=ImageChops.difference(*displays)
            bbox=d.getbbox()
            report['frames'].append({'frame':n,'rgb_sha256':[hashlib.sha256(im.tobytes()).hexdigest() for im in displays],
                                     'different_box':bbox,'max_channel_delta':max(d.tobytes()) if bbox else 0})
    seen = report['frames']
    report['distinct_original_frames'] = len({r['rgb_sha256'][0] for r in seen})
    report['exact_frames'] = sum(x['different_box'] is None for x in seen)
    if len(seen) < 24 or report['distinct_original_frames'] < 8:
        raise ValueError('insufficient matched, visibly changing title frames')
    representative = [seen[i]['frame'] for i in (0,len(seen)//2,len(seen)-1)]
    with ZipFile(opt.output,'x',ZIP_DEFLATED) as output:
        output.writestr('comparison.json',json.dumps(report,indent=2)+'\n')
        for mode,series in zip(('original','current'),images):
            for name,frames in zip(crops,series):
                if name in {'left','right'}:
                    targets = list(frames)
                    sequence = [frames[n] for n in targets]
                    clip=io.BytesIO()
                    sequence[0].save(clip,'PNG',save_all=True,append_images=sequence[1:],loop=0,
                                     duration=[round((b-a)*1000/60) for a,b in zip(targets,targets[1:])]+[17])
                    output.writestr(f'{name}-{mode}-motion.png',clip.getvalue())
                for n in representative:
                    buffer=io.BytesIO()
                    frames[n].save(buffer,'PNG')
                    output.writestr(f'{n:05}-{name}-{mode}.png',buffer.getvalue())
    with ZipFile(opt.output) as check:
        if check.testzip() is not None or len(check.namelist()) != 23:
            raise ValueError('title crop archive did not verify')
    print(json.dumps({k:v for k,v in report.items() if k!='frames'},indent=2))


if __name__=='__main__':
    main()
