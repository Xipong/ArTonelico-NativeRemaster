#!/usr/bin/env python3
"""Build an offline private HSE replay comparison. Never publish generated HTML."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import zlib

WIDTH, HEIGHT = 640, 448
NAMES = ('cpu-321.rgba', 'gpu-320.rgba', 'gpu-321.rgba', 'gpu-322.rgba', 'gpu-midpoint.rgba')

def png_rgb(rgb):
    if len(rgb) != WIDTH * HEIGHT * 3:
        raise ValueError('wrong RGB size')
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    rows = b''.join(b'\0' + rgb[y*WIDTH*3:(y+1)*WIDTH*3] for y in range(HEIGHT))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', WIDTH, HEIGHT, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b'')

def render(directory):
    data = {}
    for name in NAMES:
        path = directory / name
        if not path.is_file() or path.stat().st_size != WIDTH * HEIGHT * 4:
            raise ValueError(f'{name}: requires exact 640x448 RGBA readback')
        with path.open('rb') as stream:
            raw = stream.read(WIDTH * HEIGHT * 4 + 1)
        if len(raw) != WIDTH * HEIGHT * 4:
            raise ValueError(f'{name}: changed during read')
        data[name] = raw
    def difference(a, b):
        return sum(a[i:i+4] != b[i:i+4] for i in range(0, len(a), 4))
    reference = data['gpu-321.rgba']
    cpu_diff = difference(reference, data['cpu-321.rgba'])
    midpoint_diff = difference(reference, data['gpu-midpoint.rgba'])
    panels = []
    for name, raw in data.items():
        rgb = bytearray(WIDTH*HEIGHT*3)
        for i in range(WIDTH*HEIGHT):
            rgb[i*3:i*3+3] = raw[i*4:i*4+3]
        url = 'data:image/png;base64,' + base64.b64encode(png_rgb(rgb)).decode('ascii')
        panels.append(dict(name=name, url=url, sha256=hashlib.sha256(raw).hexdigest()))
    heat = bytearray(WIDTH*HEIGHT*3)
    for i in range(WIDTH*HEIGHT):
        if reference[i*4:i*4+4] != data['gpu-midpoint.rgba'][i*4:i*4+4]:
            heat[i*3:i*3+3] = b'\xff\x20\xc0'
    panels.append(dict(name='Midpoint RGBA difference', url='data:image/png;base64,' + base64.b64encode(png_rgb(heat)).decode('ascii'), sha256=''))
    encoded = json.dumps(panels).replace('<', '\\u003c')
    return '''<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Private HSE replay comparison</title>
<style>body{font:16px system-ui;background:#111827;color:#e5e7eb;margin:24px}main{max-width:960px;margin:auto}button,select{font:inherit;padding:8px;margin:4px}canvas{width:100%;max-width:640px;height:auto;image-rendering:pixelated;border:1px solid #64748b;background:#000}code{overflow-wrap:anywhere}p{line-height:1.5}.warn{color:#fbbf24}</style>
<main><h1>Private HSE replay comparison</h1><p class="warn">Local game-derived images. Do not upload this HTML or commit it.</p>
<p>Isolated source fixture, fixed test GS state and resident resources. Not a live game or high-refresh performance test. RGB is shown opaque; exact comparisons include all four RGBA bytes.</p>
<p>CPU vs GPU middle: <strong>''' + str(cpu_diff) + ''' differing pixels</strong>. Owned midpoint vs original middle: <strong>''' + str(midpoint_diff) + ''' differing pixels</strong>.</p>
<label>Frame <select id="frame"></select></label><button id="compare">Toggle original / midpoint</button><p id="label"></p><canvas width="640" height="448" id="view"></canvas><p>Raw RGBA SHA-256: <code id="hash"></code></p>
<p>Left/right are separate original draws, not a recorded animation. The pink difference view includes alpha-only differences even when opaque RGB looks identical.</p></main>
<script>
const panels=''' + encoded + ''';
const select=document.getElementById('frame'),ctx=document.getElementById('view').getContext('2d');
let generation=0;
for(let i=0;i<panels.length;i++){const option=document.createElement('option');option.value=i;option.textContent=panels[i].name;select.append(option);}
function show(){const token=++generation,p=panels[Number(select.value)],image=new Image();document.getElementById('label').textContent=p.name;document.getElementById('hash').textContent=p.sha256;image.onload=()=>{if(token===generation){ctx.clearRect(0,0,640,448);ctx.drawImage(image,0,0);}};image.src=p.url;}
select.value=2;select.onchange=show;document.getElementById('compare').onclick=()=>{select.value=Number(select.value)===4?2:4;show();};show();
</script>'''

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('readback_directory', type=Path)
    parser.add_argument('output_html', type=Path)
    args = parser.parse_args()
    # Exclusive creation refuses to replace any existing artifact or input.
    document = render(args.readback_directory)
    out = args.output_html.open('x', encoding='utf-8')
    try:
        with out:
            out.write(document)
    except BaseException:
        args.output_html.unlink(missing_ok=True)
        raise
    print('Private offline preview created; do not upload or commit it.')

if __name__ == '__main__':
    main()
