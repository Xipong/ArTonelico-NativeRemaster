"""Expand only the adapter's reviewed private fragments for differential mutants.

Production still compiles its normal single translation unit. This helper is
strictly test-side: it never parses/includes a guest ELF or generated AOT file.
"""
from pathlib import Path
import re

FRAGMENTS = ('at1_audio_guest_read.inc','at1_audio_trace.inc','at1_audio_replacement.inc',
             'at1_audio_adx.inc','at1_audio_loop.inc')

def adapter_source(root):
    native=Path(root)/'native'
    source=(native/'at1_native_music.cpp').read_text()
    found=re.findall(r'^#include "(at1_audio_[^"]+\.inc)"$',source,re.MULTILINE)
    if found!=list(FRAGMENTS):
        raise ValueError('audio adapter fragment order/inventory drift')
    for name in FRAGMENTS:
        marker='#include "'+name+'"\n'
        if source.count(marker)!=1:
            raise ValueError('audio adapter duplicate/missing fragment: '+name)
        fragment=(native/name).read_text()
        if re.search(r'^#include .*at1_audio_.*\.inc',fragment,re.MULTILINE):
            raise ValueError('nested audio adapter fragment is not reviewed')
        source=source.replace(marker,fragment,1)
    return source

def mutate_adapter(root, old, new):
    source=adapter_source(root)
    if old==new or source.count(old)!=1:
        raise ValueError('audio mutation must change exactly one target')
    return source.replace(old,new,1)
