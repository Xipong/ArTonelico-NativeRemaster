"""Experimental nested quote compiler admission and editor export."""
import hashlib
from pathlib import Path
import struct
import sys

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import compile_native_text_overlay as story
from export_native_text_edits import export_edits

def text(value):
    return {'kind':'text','text':value}


def test_only_balanced_plain_russian_nesting_gets_distinct_codes():
    value='«Имя „внутри“, да»'
    source=[text('ア')]
    jp='ア'.encode('cp932')
    font={jp,b'\x81\x67',b'\x81\x68'}
    target=[text(value)]
    default=story.lower(source,target,font)
    typed=story.lower(source,target,font,preserve_nested_quotes=True)
    words=lambda data:[data[i:i+2] for i in range(0,len(data)-1,2)]
    owned=story.VIRTUAL_DIALOGUE_QUOTES
    assert [w for w in words(typed) if w in owned.values()]==[owned[c] for c in '«„“»']
    assert [w for w in words(default) if w in {b'\x81\x67',b'\x81\x68'}]==[b'\x81\x67']*3+[b'\x81\x68']
    assert len(typed)==len(default)
    for unsafe in ([text(value+'ア')], [text('«Имя „внутри», да»')], [text('“Hello world”')]):
        assert story.lower(source,unsafe,font,preserve_nested_quotes=True)==story.lower(source,unsafe,font)
    for control in ('IM00', 'SC30', '#1MISYA_FEHU_EOLIA_ARTONELICO'):
        token={'kind':'opaque_ascii','hex':control.encode('ascii').hex()}
        orig=[text('ア'),token,text('ア')]
        edited=[text(value),token,text('Да')]
        assert story.lower(orig,edited,font,preserve_nested_quotes=True)==story.lower(orig,edited,font)
    cr={'kind':'opaque_ascii','hex':'4352'}
    assert story.lower([text('ア'),cr,text('ア')],[text('«Имя'),cr,text('„внутри“»')],
                       font,preserve_nested_quotes=True).count(b'CR')==1
    assert story.lower(source,target,font,choice_source=jp+b'\0',preserve_nested_quotes=True)==default

    original=jp+b'\0'
    evd=(struct.pack('<7I',1,0,0,0,0,0,len(original))+original+
         b'\0'*(4-len(original)%4)+struct.pack('<3I',0,0,0))
    header=b'AT1RU04\0'+b''.join(bytes.fromhex(story.BINDING[k]) for k in ('elf_sha256','rpk_sha256','index_sha256'))
    package=(header+struct.pack('<4I',1,1,1,len(evd))+hashlib.sha256(evd).digest()+evd+
             struct.pack('<5I',1,0,28,len(original),len(typed))+hashlib.sha256(original).digest()+typed)
    package+=hashlib.sha256(package).digest()
    assert f'Event/1.evd:dialogue/0\t0\t{value}\n' in export_edits(package)
