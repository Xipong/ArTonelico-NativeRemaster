"""Dormant, source-bound HSE ownership hooks. No presentation arming."""
import hashlib

SPANS={
 'unit_0009.cpp':(0x125c00,0x125d38,'3798a24ede0a2900cccc0fc61c4998aa94ba1e08bc8abf5de9f73f68f9a82ca3','b28c4ea0b368e73ed551ca86f772177c2bac5740f559b8fea854a5363150c0d0'),
 'unit_0036.cpp':(0x1db6e8,0x1db800,'c12eee9f37f8925da7b0df172e134d923fc5c8388d309b5581724ca9184bcce9','9a69cb8a4c11706b4bd9f6768c0a81dbfa8251f729994c5db41d02270a4457ba'),
}
HEADER='#include "at1_hse_owner_hooks.hpp"\n'

def replace_once(text,old,new):
    if text.count(old)!=1:raise ValueError('HSE ownership source seam drift')
    return text.replace(old,new,1)

def body(source,owner):
    lo,hi,*_=SPANS[owner];start=f'L_{lo:08X}:\n';end=f'L_{hi:08X}:\n'
    if source.count(start)!=1 or source.count(end)!=1:raise ValueError('HSE ownership source boundary drift')
    a,b=source.index(start),source.index(end)
    if b<=a:raise ValueError('HSE ownership inverted source boundary')
    return source[a:b]

def transform_body(original,owner):
    if hashlib.sha256(original.encode()).hexdigest()!=SPANS[owner][2]:raise ValueError('HSE ownership complete body drift')
    if owner=='unit_0009.cpp':
        changed=replace_once(original,'L_00125C00:\n','L_00125C00:\n    ps2::at1_hse_owner_hooks::reset_begin(c);\n')
        changed=replace_once(changed,'c.pc = t; return;','ps2::at1_hse_owner_hooks::reset_complete(c); c.pc = t; return;')
    else:
        changed=original
        for pc,call in ((0x1db6e8,'draw_begin'),(0x1db7a4,'draw_admit'),(0x1db7f0,'draw_complete'),(0x1db7f4,'draw_abort')):
            label=f'L_{pc:08X}:\n';changed=replace_once(changed,label,label+f'    ps2::at1_hse_owner_hooks::{call}(c);\n')
    return changed

def instrument(source,owner):
    if 'at1_hse_owner_hooks' in source:raise ValueError('HSE ownership already instrumented')
    original=body(source,owner)
    return HEADER+replace_once(source,original,transform_body(original,owner))

def inverse(source,owner):
    source=replace_once(source,HEADER,'')
    if owner=='unit_0009.cpp':
        source=replace_once(source,'    ps2::at1_hse_owner_hooks::reset_begin(c);\n','')
        source=replace_once(source,'ps2::at1_hse_owner_hooks::reset_complete(c); ','')
    else:
        for call in ('draw_begin','draw_admit','draw_complete','draw_abort'):
            source=replace_once(source,f'    ps2::at1_hse_owner_hooks::{call}(c);\n','')
    if hashlib.sha256(body(source,owner).encode()).hexdigest()!=SPANS[owner][2]:raise ValueError('HSE ownership inverse body drift')
    return source
