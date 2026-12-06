"""Index identity, not RGBA colour matching; no retail bytes in the repository."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import importlib.util
import io
import hashlib
import tempfile
import os
import struct
import subprocess
import pytest
from PIL import Image,PngImagePlugin

ROOT=Path(__file__).resolve().parents[3]
spec=importlib.util.spec_from_file_location('indexed_editor',ROOT/'tools/edit_indexed_tim2.py')
editor=importlib.util.module_from_spec(spec);spec.loader.exec_module(editor)


def cli(args):
    return subprocess.run([sys.executable, ROOT / 'tools/edit_indexed_tim2.py', *args],
                          capture_output=True, timeout=15).returncode


def digest(data):
    return hashlib.sha256(data).hexdigest()


def convert(operation, data, png=None, *, confirmed_baseline_sha256=None, allow_palette_rgb=False):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        source, output = root / 'source.tm2', root / 'result'
        source.write_bytes(data)
        args = [sys.executable, ROOT / 'tools/edit_indexed_tim2.py', operation,
                '--baseline', source, '--output', output]
        if png is not None:
            edition = root / 'edited.png'
            edition.write_bytes(png)
            args.extend(['--png', edition])
        if confirmed_baseline_sha256:
            args.extend(['--confirm-baseline-sha256', confirmed_baseline_sha256])
        if allow_palette_rgb:
            args.append('--allow-palette-rgb')
        proc = subprocess.run(args, text=True, capture_output=True, timeout=15)
        assert source.read_bytes() == data
        if proc.returncode:
            assert not output.exists()
            raise ValueError(proc.stderr)
        return output.read_bytes()


def export_png(data):
    return convert('export', data)


def import_png(data, png, **options):
    return convert('import', data, png, **options)


def baseline(bits=8,ct=3):
    colors=256 if bits==8 else 16
    indices=bytes([0,1,2,3,8,9,14,15])
    pixels=indices if bits==8 else bytes(indices[i]|indices[i+1]<<4 for i in range(0,8,2))
    palette=b''.join(bytes((i,i^17,i^31,(0,1,63,127,128,129,255)[i%7])) for i in range(colors))
    data=bytearray(64)+pixels+palette
    data[:4]=b'TIM2';data[4]=4;struct.pack_into('<H',data,6,1)
    struct.pack_into('<IIIHHBBBBHHQQ',data,16,len(data)-16,len(palette),len(pixels),48,colors,0,1,ct,5 if bits==8 else 4,4,2,0x123456789abcdef0,0x1122334455667788)
    return bytes(data)


def save(image,baseline_sha):
    info=PngImagePlugin.PngInfo();info.add_text('at1-indexed-tim2-baseline-sha256',baseline_sha)
    result=io.BytesIO();image.save(result,format='PNG',pnginfo=info,transparency=image.info.get('transparency'),bits=8,optimize=False)
    return result.getvalue()


@pytest.mark.parametrize('version',[3,4])
@pytest.mark.parametrize('bits,ct',[(4,3),(4,131),(8,3),(8,131)])
def test_exact_noop_and_index_only(bits,ct,version):
    data=bytearray(baseline(bits,ct));data[4]=version
    raw=bytes(data);png=export_png(raw)
    assert import_png(raw,png)==raw
    with Image.open(io.BytesIO(png)) as image:
        assert image.tobytes()==bytes([0,1,2,3,8,9,14,15])
        image.putpixel((0,0),15);image.putpixel((1,0),14)
        changed=import_png(raw,save(image,digest(raw)))
    expected=bytearray(raw)
    if bits==4:expected[64]=0xef
    else:expected[64:66]=bytes([15,14])
    assert changed==expected
    assert changed[:64]==raw[:64] and changed[64+(8 if bits==8 else 4):]==raw[64+(8 if bits==8 else 4):]


def test_csm1_exchange_alpha_and_duplicate_colours():
    raw=bytearray(baseline());end=64+8
    raw[end+4:end+8]=raw[end:end+4] # duplicate colours must not collapse indices
    raw=bytes(raw)
    with Image.open(io.BytesIO(export_png(raw))) as image:
        rgb = bytes(image.getpalette())
    assert rgb[8*3:8*3+3]==raw[end+16*4:end+16*4+3]
    assert raw[end+5*4+3]==129
    assert import_png(raw,export_png(raw))==raw
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.putpixel((0,0),1)
        changed=import_png(raw,save(image,digest(raw)))
    assert changed[64]==1 and changed[65:]==raw[65:]


@pytest.mark.parametrize('offset,value',[(4,2),(5,1),(6,2),(28,49),(32,1),(33,2),(34,67),(35,3),(30,17)])
def test_unknown_layout_refused(offset,value):
    raw=bytearray(baseline());raw[offset]=value
    with pytest.raises(ValueError):export_png(bytes(raw))
    with pytest.raises(ValueError):import_png(bytes(raw),export_png(baseline()),allow_palette_rgb=True)


def test_padding_and_odd_psmt4_refused():
    raw=baseline(4)
    with pytest.raises(ValueError):export_png(raw+b'\0')
    data=bytearray(raw);struct.pack_into('<HH',data,36,3,1)
    with pytest.raises(ValueError):export_png(bytes(data))


@pytest.mark.parametrize('mutation',['rgba','palette','alpha','size','index','binding'])
def test_png_refusals(mutation):
    raw=baseline(4)
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load()
        if mutation=='rgba':
            out=io.BytesIO();image.convert('RGBA').save(out,format='PNG');png=out.getvalue()
        else:
            if mutation=='palette':palette=image.getpalette();palette[0]^=1;image.putpalette(palette)
            elif mutation=='alpha':a=bytearray(image.info['transparency']);a[0]^=1;image.info['transparency']=bytes(a)
            elif mutation=='size':image=image.resize((2,2))
            elif mutation=='index':image.putpixel((0,0),16)
            png=save(image,'0'*64 if mutation=='binding' else digest(raw))
    with pytest.raises(ValueError):import_png(raw,png)


def test_png_bounds_before_decoder(monkeypatch):
    raw=baseline();png=bytearray(editor.export_png(raw));struct.pack_into('>I',png,16,0xffffffff)
    monkeypatch.setattr(editor.Image,'open',lambda *a,**k:pytest.fail('decoder reached before dimension guard'))
    with pytest.raises(ValueError):editor.import_png(raw,bytes(png))


def test_existing_decoder_supported_parity():
    sys.path.insert(0,str(ROOT/'tools'))
    try:
        import extract_texture_localization as decoder
        for bits,ct in ((4,3),(4,131),(8,3),(8,131)):
            raw=baseline(bits,ct);old,_=decoder.decode_tm2(raw)
            with Image.open(io.BytesIO(export_png(raw))) as image:
                assert image.convert('RGBA').convert('RGB').tobytes()==old.convert('RGB').tobytes()
    finally:sys.path.pop(0)


def test_cli_no_overwrite_and_isolated_import(tmp_path):
    raw=baseline();source=tmp_path/'source.tm2';source.write_bytes(raw)
    png=tmp_path/'edit.png';out=tmp_path/'edited.tm2'
    assert cli(['export','--baseline',str(source),'--output',str(png)])==0
    assert cli(['import','--baseline',str(source),'--png',str(png),'--output',str(out)])==0
    assert out.read_bytes()==raw and source.read_bytes()==raw
    assert cli(['import','--baseline',str(source),'--png',str(png),'--output',str(source)]) != 0
    assert source.read_bytes()==raw



@pytest.mark.parametrize('palette_rgb',[False,True])
def test_private_at_battle_png_to_rebind_session(tmp_path,monkeypatch,palette_rgb):
    import json
    proof_path=os.environ.get('AT1_NONFONT_REFERENCE_PROOF')
    disc=os.environ.get('AT1_NATIVE_DISC');elf=os.environ.get('AT1_ELF')
    if not all((proof_path,disc,elf)):pytest.skip('private original reference/disc/ELF not supplied')
    import test_edit_native_resources as runtime_test
    from test_native_resource_manifest import producer
    proof=json.loads(Path(proof_path).read_text());raw=Path(proof['decoded_path']).read_bytes()
    assert digest(raw)==proof['decoded_sha256']=='26ad39b9aec4b37b82a0bcdc2634e6e3a7bc44e8105af8e689f7af94b135469a'
    assert proof['original_only'] is True and proof['elf_sha256']==producer.ELF_SHA256
    png=export_png(raw);assert import_png(raw,png)==raw
    with Image.open(io.BytesIO(png)) as image:
        image.load();image.putpixel((0,0),(image.getpixel((0,0))+1)%256)
        if palette_rgb:
            colors=image.getpalette();colors[24]^=1;image.putpalette(colors)
        ordinary=io.BytesIO();image.save(ordinary,format='PNG')
        edited=import_png(raw,ordinary.getvalue(),confirmed_baseline_sha256=digest(raw),allow_palette_rgb=palette_rgb)
    differences=[i for i,(a,b) in enumerate(zip(raw,edited)) if a!=b]
    clut_start=64+editor.layout(raw)[0]['image_bytes']
    assert differences==([64,clut_start+16*4] if palette_rgb else [64])
    logical='res/TIM/battle/AT_BATTLE.tm2'
    refs=tmp_path/'references';path=refs/logical;path.parent.mkdir(parents=True);path.write_bytes(raw)
    blob,receipt=producer.build(elf,None,refs,root_name='fpack/battle.fp',includes=[logical+'.lzr'],native_disc=disc)
    assert receipt['assets'][0]['sha256']==proof['decoded_sha256']
    monkeypatch.setattr(runtime_test,'resized',lambda:edited)
    target=tmp_path/'session';target.mkdir()
    runtime_test.test_producer_generated_header_actual_session((blob,receipt,producer.PROFILE),target,False)
    assert path.read_bytes()==raw


def test_windows_io_is_not_advertised(tmp_path,monkeypatch):
    monkeypatch.setattr(sys,'platform','win32')
    with pytest.raises(ValueError,match='Linux/WSL'):editor.bounded_read(tmp_path/'input',16)


def test_png_animation_and_partial_chunks_refused():
    raw=baseline();png=export_png(raw)
    with pytest.raises(ValueError):import_png(raw,png[:-1])
    with Image.open(io.BytesIO(png)) as image:
        image.load();second=image.copy();second.putpixel((0,0),15)
        out=io.BytesIO();image.save(out,format='PNG',save_all=True,append_images=[second],duration=100,loop=0)
    with pytest.raises(ValueError):import_png(raw,out.getvalue())


def test_symlink_input_and_output_refused(tmp_path):
    source=tmp_path/'original';source.write_bytes(baseline())
    link=tmp_path/'link';link.symlink_to(source)
    png = tmp_path / 'texture.png'
    assert cli(['export', '--baseline', link, '--output', png]) != 0
    assert not png.exists()
    assert cli(['export', '--baseline', source, '--output', link]) != 0
    assert link.is_symlink()
    assert source.read_bytes()==baseline()


def test_ordinary_editor_save_requires_explicit_baseline():
    raw=baseline()
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load();image.putpixel((0,0),15)
        output=io.BytesIO();image.save(output,format='PNG')
    png=output.getvalue()
    with pytest.raises(ValueError,match='confirm-baseline-sha256'):import_png(raw,png)
    changed=import_png(raw,png,confirmed_baseline_sha256=digest(raw))
    assert changed[64]==15 and changed[:64]+changed[65:]==raw[:64]+raw[65:]
    with pytest.raises(ValueError,match='explicit baseline'):import_png(raw,png,confirmed_baseline_sha256='0'*64)
    with Image.open(io.BytesIO(png)) as image:wrong=save(image,'0'*64)
    with pytest.raises(ValueError,match='marker mismatch'):import_png(raw,wrong,confirmed_baseline_sha256=digest(raw))


def test_png_transparency_representation_not_raw_alpha():
    data=bytearray(baseline());end=72
    for i in range(256):data[end+i*4+3]=128 if i%2 else 255
    raw=bytes(data)
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load();image.info.pop('transparency')
        png=save(image,digest(raw))
    assert import_png(raw,png)==raw
    data[end+3]=0;raw=bytes(data)
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load();image.info['transparency']=b'\0' # remaining entries implicit opaque
        png=save(image,digest(raw))
    assert import_png(raw,png)==raw


@pytest.mark.parametrize('bits,ct',[(4,3),(4,131),(8,3),(8,131)])
def test_explicit_palette_rgb_edit_all_entries(bits,ct):
    raw=baseline(bits,ct);count=16 if bits==4 else 256
    p,indices,_,_=editor.layout(raw)
    assert import_png(raw,export_png(raw),allow_palette_rgb=True)==raw
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load();palette=image.getpalette()
        # Include duplicate colours deliberately: index identities are not colours.
        for i in range(count):palette[i*3:i*3+3]=[17,i//2,93]
        image.putpalette(palette);png=save(image,digest(raw))
    with pytest.raises(ValueError):import_png(raw,png)
    changed=import_png(raw,png,allow_palette_rgb=True)
    start=64+p['image_bytes']
    assert changed[:start]==raw[:start] and len(changed)==len(raw)
    for i in range(count):
        stored=(i&~24)|((i&8)<<1)|((i&16)>>1) if bits==8 and ct==3 else i
        pos=start+4*stored
        assert changed[pos:pos+3]==bytes([17,i//2,93])
        assert changed[pos+3]==raw[pos+3]
    assert editor.layout(changed)[1]==indices
    with Image.open(io.BytesIO(export_png(changed))) as image:
        assert image.getpalette()==palette


def test_palette_opt_in_does_not_relax_alpha_padding_binding():
    raw=baseline(4)
    for mutation in ('alpha','padding','marker'):
        with Image.open(io.BytesIO(export_png(raw))) as image:
            image.load()
            if mutation=='alpha':
                alpha=bytearray(image.info['transparency']);alpha[0]^=1;image.info['transparency']=bytes(alpha)
            if mutation=='padding':
                palette=image.getpalette();palette[16*3]=1;image.putpalette(palette)
            png=save(image,'0'*64 if mutation=='marker' else digest(raw))
        with pytest.raises(ValueError):import_png(raw,png,allow_palette_rgb=True)


def test_palette_cli(tmp_path):
    raw=baseline();source=tmp_path/'source.tm2';source.write_bytes(raw)
    png=tmp_path/'edit.png';out=tmp_path/'changed.tm2'
    with Image.open(io.BytesIO(export_png(raw))) as image:
        image.load();palette=image.getpalette();palette[24]^=1;image.putpalette(palette)
        png.write_bytes(save(image,digest(raw)))
    args=['import','--baseline',str(source),'--png',str(png),'--output',str(out)]
    assert cli(args) != 0
    assert not out.exists()
    assert cli(args+['--allow-palette-rgb'])==0
    assert out.read_bytes()!=raw and source.read_bytes()==raw
    assert cli(['export','--baseline',str(source),'--output',str(tmp_path/'bad.png'),'--allow-palette-rgb']) != 0
