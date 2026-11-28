import base64
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import zlib

ROOT=Path(__file__).resolve().parents[3]
spec=importlib.util.spec_from_file_location('preview',ROOT/'tools/hse_replay_preview.py')
preview=importlib.util.module_from_spec(spec);spec.loader.exec_module(preview)

def test_preview(tmp_path):
    raw=bytes((17,29,43,128))*640*448
    for name in preview.NAMES:(tmp_path/name).write_bytes(raw)
    doc=preview.render(tmp_path)
    assert '0 differing pixels' in doc and 'https://' not in doc and 'http://' not in doc
    panels=json.loads(doc.split('const panels=',1)[1].split(';\nconst select',1)[0])
    assert len(panels)==6
    blob=base64.b64decode(panels[0]['url'].split(',',1)[1]);assert blob[:8]==b'\x89PNG\r\n\x1a\n'
    at=8;payload=b''
    while at<len(blob):
        n=struct.unpack_from('>I',blob,at)[0];kind=blob[at+4:at+8];body=blob[at+8:at+8+n]
        assert struct.unpack_from('>I',blob,at+8+n)[0]==zlib.crc32(kind+body)
        if kind==b'IDAT':payload+=body
        at+=n+12
    pixels=zlib.decompress(payload);assert pixels==(b'\0'+bytes((17,29,43))*640)*448
    # Alpha-only mismatch remains visible in metrics and heat map.
    changed=bytearray(raw);changed[3]=0;(tmp_path/'gpu-midpoint.rgba').write_bytes(changed)
    assert '1 differing pixels' in preview.render(tmp_path)
    output=tmp_path/'preview.html';output.write_text('preserve')
    result=subprocess.run([sys.executable,str(ROOT/'tools/hse_replay_preview.py'),str(tmp_path),str(output)],capture_output=True)
    assert result.returncode!=0 and output.read_text()=='preserve'
    (tmp_path/'gpu-320.rgba').write_bytes(b'bad')
    try:preview.render(tmp_path)
    except ValueError:pass
    else:assert False
