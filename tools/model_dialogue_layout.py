#!/usr/bin/env python3
"""Export native planner observations for editorial review, not a rendering/quality gate."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile
from collections import Counter

from compile_native_text_overlay import VIRTUAL_ASCII, VIRTUAL_PUNCTUATION, story_control

ROOT = Path(__file__).resolve().parents[1]
VIRTUAL = {wire: scalar for scalar, wire in (VIRTUAL_ASCII | VIRTUAL_PUNCTUATION).items()}

# Derived at runtime only; not wire edits to the compiled story.
VIRTUAL.update({b'\xf0\xa4': '«', b'\xf0\xa5': '»'})

def lines(raw):
    """Printable review notation, not a reconstruction of actual raster ink."""
    at=0; rows=['']; commands=[]
    while at<len(raw)-1:
        if raw[at]>=128:
            pair=raw[at:at+2]
            try:
                rows[-1]+=VIRTUAL.get(pair) or pair.decode('cp932')
            except UnicodeDecodeError:
                rows[-1]+=f'〔CP932 {pair.hex()}〕'
            at+=2
            continue
        kind,n,param=story_control(raw,at)
        wire=raw[at:at+n].decode('ascii')
        if kind=='newline':
            rows.append('')
        else:
            commands.append({'offset':at,'row':len(rows)-1,'kind':kind,'wire':wire})
            if kind in {'image','alternate_font','legacy_ascii'}:
                # The review notation marks authored non-text without calling it a string of native glyphs.
                rows[-1]+=f'〔{wire}〕'
        at+=n
    return rows,commands

def convert(source, out, profile):
    counts,errors,maxrows={},{},{}
    ids=set()
    backend=(f"production plan_layout / retail ELF RAM fixture / portable bundled Mplus stb, "
             f"em{profile['em_height_px']} baseline{profile['baseline_from_tile_top_px']}; not Windows GDI")
    for r in csv.DictReader(source,delimiter='\t'):
        name=r['profile']
        columns,tail,name_box=(int(r[key]) for key in ('columns','tail','speaker'))
        cell_x,cell_y,pitch_extra=(int(r[key])/16 for key in ('cell_x','cell_y','pitch_extra'))
        count=counts.setdefault(name,Counter())
        histogram=maxrows.setdefault(name,Counter())
        refusals=errors.setdefault(name,Counter())
        ids.add(r['id'])
        raw=bytes.fromhex(r['authored_hex'])
        layout=bytes.fromhex(r['layout_hex'])
        if layout:
            visual,commands=lines(layout)
            assert len(visual)==int(r['rows'])
        else:
            visual=None
            commands=None
        row={
            'id':r['id'],
            'evidence':'modelled',
            'profile':name,
            'backend':backend,
            'rows':visual,
            'geometry':{
                'balloon_style':0,
                'fixture_cell_x_px':cell_x,
                'fixture_cell_y_px':cell_y,
                'fixture_line_extra_px':pitch_extra,
                'fixture_columns':columns,
                'fixture_initial_text_width_px':columns*cell_x,
                'fixture_tail':tail,
                'fixture_name_header':bool(name_box),
                'live_bounds':None,
            },
            'authored_cr':int(r['authored_cr']),
            'inserted_cr':int(r['inserted_cr']) if visual is not None else None,
            'stock_cp932_pairs_excluding_space':int(r['stock_pairs']),
            'target_sha256':hashlib.sha256(raw).hexdigest(),
            'metric_glyphs':int(r['metric_glyphs']) if layout else None,
            'adaptive_width_extra_px':int(r['adaptive_width_extra16'])/16 if layout else None,
            'max_row_advance_px':int(r['max_plain_row_advance16'])/16 if r['max_plain_row_advance16'] else None,
            'controls':commands,
            'wire_sha256':hashlib.sha256(layout).hexdigest() if layout else None,
        }
        if visual is None:
            row['reason']=r['status']
            refusals[r['status']]+=1
            count['model_refusal']+=1
        else:
            if row['adaptive_width_extra_px']:
                count['adaptive_width_cases']+=1
            if row['inserted_cr']:
                count['new_wrap']+=1
            if row['stock_cp932_pairs_excluding_space']:
                count['at_least_one_stock_pair']+=1
            histogram[len(visual)]+=1
            count['attempt_with_rows']+=1
        out.write(json.dumps(row,ensure_ascii=False,separators=(',',':'))+'\n')
    return {
        'evidence':'modelled',
        'dialogue_ids':len(ids),
        'cases':sum(c['attempt_with_rows']+c['model_refusal'] for c in counts.values()),
        'counts':counts,'errors':errors,'row_count_distribution':maxrows,
    }

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--installed-game-data',type=Path,required=True)
    parser.add_argument('--story',type=Path,required=True,help='compiled AT1RU04 story package')
    parser.add_argument('--text-edits',type=Path,help='optional AT1TEXT1 file for this exact story package')
    parser.add_argument('--out',type=Path,required=True,help='new output directory')
    parser.add_argument('--cxx',default=os.getenv('CXX','g++'),help='GNU-like Linux C++20 driver')
    args=parser.parse_args()
    fonts=json.loads((ROOT/'assets/fonts/profiles.json').read_text(encoding='utf-8'))
    profile=next(entry for entry in fonts['profiles'] if entry['id']=='mplus-rounded-medium')
    font=ROOT/profile['file']
    cxx=shlex.split(args.cxx)
    if not sys.platform.startswith('linux') or not cxx:
        parser.error('the portable metric fixture requires Linux and a C++20 driver')
    story_sha256=hashlib.sha256(args.story.read_bytes()).hexdigest()
    args.out.mkdir(parents=True,exist_ok=False)
    native=ROOT/'native'
    sources=[ROOT/'tools/model_dialogue_layout.cpp',*[native/f'at1_{unit}.cpp' for unit in
             ('game_data_layout','font_raster','name_text','story_controls','ui_text')],
             *sorted((native/'ui/text').glob('*.cpp'))]
    with tempfile.TemporaryDirectory(prefix='at1-model-dialogue-') as tmp:
        binary=Path(tmp)/'model'
        subprocess.run([*cxx,'-pipe','-std=c++20','-O2','-pthread',f'-I{native}',
                        f"-I{ROOT/'tests'}",f"-I{ROOT/'upstream/runtime/runtime/include'}",
                        '-I',Path(os.environ.get('PS2_RUNTIME_ROOT', ROOT/'upstream/runtime/core'))/'runtime/include',
                        f'-DAT1_DIALOGUE_MODEL_FONT_SHA256="{profile["sha256"]}"',*sources,'-o',binary],
                       check=True)
        cmd=[binary,args.story,args.installed_game_data,font,str(profile['em_height_px']),
             str(profile['baseline_from_tile_top_px'])]
        if args.text_edits:
            cmd.append(args.text_edits)
        rows=Path(tmp)/'layout.tsv'
        with rows.open('w',encoding='utf-8') as tsv:
            subprocess.run(cmd,stdout=tsv,check=True)
        with rows.open(newline='',encoding='utf-8') as source:
            with (args.out/'modelled.jsonl').open('w',encoding='utf-8') as out:
                summary=convert(source,out,profile)
        if hashlib.sha256(args.story.read_bytes()).hexdigest()!=story_sha256:
            raise RuntimeError('story package changed during model replay')
        summary.update({'story_sha256':story_sha256,
                        'font_sha256':profile['sha256']})
        (args.out/'summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2)+'\n',
                                               encoding='utf-8')

if __name__=='__main__':
    main()
