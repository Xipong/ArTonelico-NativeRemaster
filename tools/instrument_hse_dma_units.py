"""Dormant HSE append/PATH3 scopes, composed after source-owner hooks."""
import hashlib
import instrument_hse_owner_units as owner_hooks
SPANS={
 'unit_0001.cpp':(0x10694c,0x106a0c,'05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be','5b815340e28a08c19911a54ca1764f09dd744fe34bf678959354ab10ff4b37fe'),
 'unit_0009.cpp':(0x126328,0x126f18,'84146cc968f547e8851091b1697adcc284a2a2f18cd958e0ab82b770ccf78c3c','f0aeb939819dac10900ce692d5a39e5c46b4830bb3c14cbc1f21d036f5199242'),
}
OWNERS=('unit_0001.cpp','unit_0009.cpp','unit_0036.cpp')
HEADER='#include "at1_hse_dma_hooks.hpp"\n'
once=owner_hooks.replace_once


def validate_body(source, unit):
    if hashlib.sha256(source.encode()).hexdigest() != SPANS[unit][2]:
        raise ValueError('HSE DMA source body drift')


def transform_body(original,unit):
    validate_body(original, unit)
    if unit=='unit_0001.cpp':
        changed=once(original,'L_0010694C:\n','L_0010694C:\n    ps2::at1_hse_dma_hooks::flush_begin(c);\n')
        return once(changed,'c.pc = t; return;','ps2::at1_hse_dma_hooks::flush_complete(c); c.pc = t; return;')
    changed=original
    for pc,call in ((0x126790,'append_begin'),(0x126abc,'reject_rotated'),(0x126ea0,'append_complete')):
        label=f'L_{pc:08X}:\n';changed=once(changed,label,label+f'    ps2::at1_hse_dma_hooks::{call}(c);\n')
    return changed

def instrument(source,unit):
    if unit not in OWNERS or 'at1_hse_dma_hooks' in source:raise ValueError('HSE DMA unsupported/already instrumented')
    if unit in owner_hooks.SPANS:owner_hooks.inverse(source,unit) # authenticate composed owner hooks
    if unit in SPANS:
        lo,hi,*_=SPANS[unit];a=f'L_{lo:08X}:\n';b=f'L_{hi:08X}:\n'
        if source.count(a)!=1 or source.count(b)!=1:raise ValueError('HSE DMA source boundaries')
        original=source[source.index(a):source.index(b)]
        source=once(source,original,transform_body(original,unit))
    calls={'unit_0009.cpp':(('reset_begin','cancel_if_tracking'),),'unit_0036.cpp':(('draw_begin','cancel_if_tracking'),('draw_admit','begin_after_admit'),('draw_complete','complete_after_receipt'),('draw_abort','abort_after_wrapper'))}
    for before,after in calls.get(unit,()):
        line=f'    ps2::at1_hse_owner_hooks::{before}(c);\n';source=once(source,line,line+f'    ps2::at1_hse_dma_hooks::{after}(c);\n')
    return HEADER+source

def inverse(source,unit):
    changed=source
    source=once(source,HEADER,'')
    calls={'unit_0001.cpp':('flush_begin',),'unit_0009.cpp':('append_begin','reject_rotated','append_complete','cancel_if_tracking'),'unit_0036.cpp':('cancel_if_tracking','begin_after_admit','complete_after_receipt','abort_after_wrapper')}
    for call in calls[unit]:source=once(source,f'    ps2::at1_hse_dma_hooks::{call}(c);\n','')
    if unit=='unit_0001.cpp':source=once(source,'ps2::at1_hse_dma_hooks::flush_complete(c); ','')
    # Full forward equality validates that no unknown edits were erased.
    if instrument(source,unit)!=changed:raise ValueError('HSE DMA inverse drift')
    return source


# Qualification scope is separate from the dormant source-observer stage.
# Texture labels share only the exact inverse used for validation, never the
# transformed data. Retain all canonical predecessor checks below it.
SHADOW_HEADER = '#include "at1_hse_pose_transfer.hpp"\n'
SHADOW_CALL = 'if (depth < kMaxDepth) unit_008F(c, 239u, depth + 1u);'
SHADOW_SCOPE = 'if (depth < kMaxDepth) { const ps2::at1_hse_pose_transfer::FlushSite at1_flush_site(c); unit_008F(c, 239u, depth + 1u); }'
SHADOW_SITES = (
    (0x10694c,0x106a0c,'2d20c35b966f4e3564b45ba1ac606c4efabfad1d0b1bf7f1b57846947dddfdcd', (
        ('L_0010694C:\n','    ps2::at1_hse_dma_hooks::flush_begin(c);\n'),
        ('L_001069D0:\n','    at1::native_packets::discard_pending();\n'),
        ('set32(c.r[29], c.r[29].w[0] + 32u);  ','ps2::at1_hse_dma_hooks::flush_complete(c); '))),
    (0x106a0c,0x106b50,'e371a0bd03f240dceccd03c0ba0cd4afc93d9dd2728aa225098619a4e549404d', (
        ('L_00106A90:\n','    at1::native_packets::discard_pending();\n'),)),
)


def shadow_flush_scopes(source, inverse=False):
    for lo,hi,pin,edits in SHADOW_SITES:
        begin,end=(f'\nL_{pc:08X}:\n' for pc in (lo,hi))
        if source.count(begin)!=1 or source.count(end)!=1:
            raise ValueError('HSE Shadow AOT body drift: flush labels')
        scope=source[source.index(begin):source.index(end)]
        original=once(scope,SHADOW_SCOPE,SHADOW_CALL) if inverse else scope
        raw=original
        for label,hook in edits:
            if raw.count(label+hook)>1:
                raise ValueError('HSE Shadow AOT body drift: duplicate flush hook')
            raw=raw.replace(label+hook,label,1)
        if hashlib.sha256(raw.encode('ascii')).hexdigest()!=pin:
            raise ValueError('HSE Shadow AOT body drift: flush')
        source=once(source,scope,original if inverse else once(original,SHADOW_CALL,SHADOW_SCOPE))
    return source


def shadow_flush(source):
    return SHADOW_HEADER+shadow_flush_scopes(source)


def shadow_flush_original(source):
    if not source.startswith(SHADOW_HEADER):
        raise ValueError('HSE Shadow AOT body drift: flush header')
    original=shadow_flush_scopes(source[len(SHADOW_HEADER):],inverse=True)
    if shadow_flush(original)!=source:
        raise ValueError('HSE Shadow AOT body drift: flush round trip')
    return original
