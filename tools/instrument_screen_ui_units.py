"""Translate the authenticated UI authors into native screen draw values."""
from hashlib import sha256
import re
from instrument_effect_asset_units import body

# Complete authored portions, split only at the generated 16-KiB unit seam.
SPANS={
 'unit_0004.cpp':((0x111844,0x1119f0),(0x113e98,None)),
 'unit_0005.cpp':((0x114000,0x114764),(0x1147e8,0x114a28),(0x114ccc,0x114f44),(0x115a28,0x115cbc)),
 'unit_0008.cpp':((0x120000,0x120f24),),
}
PINS={
    0x111844: '3a59dc821133481c0f7cfca5417c2485a51cd0ac6a75015ecf580b90812a89bf',
    0x113e98: '020eb51900557e6432fcb2128a7798ea67c00060e1d8b1072132fc94af3e601c',
    0x114000: 'f2c845a0036b87607a9eb6e323bd0b449357eaf2565f492eecce25ba7b118f88',
    0x1147e8: '66ec1efcb9e95d850b56e50c43a881467b7b3ac767d5d206189e9353dd879f65',
    0x114ccc: '9d25ba054afec95819cf2683128a78418193abc383f394888a81b338514e2093',
    0x115a28: 'ecebfd38e981a79f9fec26f878d29ef4628cadfa634402998ced55edfac41c04',
    0x120000: '4ad97c60ec74c10e7e37eafe958d44c0f516be75a6a3b3515f2fd5f40e124cd3',
}

def section(text,lo,hi):
    if hi is not None:return body(text,lo,hi)
    start=text.index(f'\nL_{lo:08X}:\n')
    return text[start:text.rindex('\n}\n\n}')]

def original(text):
    # Earlier producers already authenticate their own observations. Remove
    # only those exact non-owning hooks to bind the complete source program.
    patterns=(
      r'    \(void\)ps2::at1_widescreen::session\(\)\.(?:party_panel_xyz|category_arrow_xyz)\([^\n]*\);\n',
      r'    ps2::at1_widescreen::session\(\)\.(?:hud_panel_store|portrait_packet_store|quad_texture_store|category_arrow_quad)\([^\n]*?\);(?:\n|(?=  if \(t\)))',
      r'    ps2::at1_battle_hud::(?:record_party_sprite|record_burst_fill)\([^\n]*\);\n',
      r'    ps2::at1_system_menu::observe_root_(?:sprite|meter)\([^\n]*\);\n',
      r'    ps2::at1_ui_texture_source::stage_record_sprite\(c\);\n',
      r'    if \(ps2::at1_ui_texture_source::prepare_record_sprite\(c\)\) goto L_00111900;\n',
      r'    if \(ps2::at1_widescreen::session\(\)\.emit_encounter_packet_tail\(c\)\) goto L_00114A04;\n',
    )
    for pattern in patterns:text=re.sub(pattern,'',text)
    return re.sub(r'\s+','',text)

def validate(name,text,elf):
    for lo,hi in SPANS.get(name,()):
        part=section(text,lo,hi)
        if sha256(original(part).encode()).hexdigest()!=PINS[lo]:
            raise ValueError(f'native screen complete source AOT drift: {lo:#x}')


def retired(text,keep):
    labels=re.findall(r'^L_([0-9A-F]{8}):$',text,re.M)
    labels=[pc for pc in labels if int(pc,16) not in keep]
    return ''.join(f'\nL_{pc}:\n' for pc in labels)+('    throw std::runtime_error("Retired screen transport continuation");\n' if labels else '')

def replace(text,lo,hi,new,keep=()):
    old=section(text,lo,hi)
    return text.replace(old,new+retired(old,set(keep)),1)

def draw_source(expression,source,kind,observer=''):
    return (f'    {{auto draw=ps2::at1_ui_screen::{expression};\n'
        f'     ps2::at1_widescreen::session().screen_draw(c,{source},{kind}u,draw);\n'+observer+
        '     ps2::at1_widescreen::session().submit_screen(c,draw);}\n')

def simple(text,first,ready,end,expression,source,kind,budget,observer=''):
    new=f'\nL_{first:08X}:\n'
    new+=f'\nL_{ready:08X}:\n'+draw_source(expression,source,kind,observer)
    new+=f'    c.budget-={budget};\n    goto L_{end:08X};\n'
    return replace(text,first,end,new,(first,ready))


def capture_path(text,first,last,anchor,condition,target,cost,setup='',after=False):
    old=section(text,first,last)
    if old.count(anchor)!=1:raise ValueError(f'captured UI source boundary changed: {first:#x}')
    gate=(f'    if({condition}) {{\n    {setup}\n'
          f'        c.budget-={cost};goto L_{target:08X};\n    }}\n')
    changed=old.replace(anchor,anchor+gate if after else gate+anchor,1)
    return text.replace(old,changed,1)


def capture_resources(name,text):
    # Reserved display and captured surfaces have explicit native owners.
    # Palette selectors and image residency callbacks have no surface owner.
    if name=='unit_0004.cpp':
        text=capture_path(text,0x111844,0x1119f0,'L_00111880:\n',
            'c.r[5].w[0]-2u<3u',0x111900,19,'    c.r[16].d[0]=c.r[4].d[0];')
        text=capture_path(text,0x113e98,None,
            '    c.r[14].sd[0] = static_cast<std::int16_t>(ld16((c.r[5].w[0])));\n',
            'unsigned(ld16(c.r[16].w[0]))-2u<3u',0x113f34,9,'    c.r[15].d[0]=0xa80000u;')
        text=capture_path(text,0x113e98,None,'L_00113F54:\n',
            'c.r[18].w[0]-2u<3u',0x113fe8,25,'    c.r[17].d[0]=c.r[19].d[0];',True)
    elif name=='unit_0005.cpp':
        for first,last,source,index,target in ((0x1147e8,0x114a28,17,18,0x1148ec),
                (0x114ccc,0x114f44,17,19,0x114dd8),(0x115a28,0x115cbc,16,18,0x115b3c)):
            text=capture_path(text,first,last,
                '    c.r[14].sd[0] = static_cast<std::int16_t>(ld16((c.r[5].w[0])));\n',
                f'unsigned(ld16(c.r[{source}].w[0]))-2u<3u',target,33,f'    c.r[{index}].d[0]=ld16(c.r[{source}].w[0]);')
        text=capture_path(text,0x11449c,0x114720,
            '    c.r[17].sd[0] = static_cast<std::int16_t>(ld16((c.r[16].w[0])));\n',
            'unsigned(ld16(c.r[16].w[0]))-2u<3u',0x11464c,63,
            '    c.r[17].d[0]=ld16(c.r[16].w[0]);c.r[16].d[0]=c.r[19].d[0];')
        old=section(text,0x11449c,0x114520)
        changed=old
        for offset,vertical in ((22,'false'),(24,'true')):
            load=f'ld16((c.r[14].w[0] + {offset}u))'
            if changed.count(load)!=1:raise ValueError('captured mirrored extent changed')
            changed=changed.replace(load,
                f'(ld16(c.r[16].w[0])==4u?ps2::at1_ui_screen::capture_extent({vertical}):{load})',1)
        text=text.replace(old,changed,1)
    else:
        text=capture_path(text,0x120250,0x1202e0,
            '    c.r[14].sd[0] = static_cast<std::int16_t>(ld16((c.r[13].w[0] + 80u)));\n',
            'unsigned(ld16(c.r[13].w[0]+80u))-2u<3u',0x1202e0,23,'    set32(c.r[16],c.r[13].w[0]+80u);')
        for first,last,index,target,cost,reg in ((0x120368,0x120430,18,0x12048c,51,14),
                (0x120570,0x120620,20,0x12067c,32,15),
                (0x12085c,0x1208ac,21,0x120908,31,15),
                (0x120b1c,0x120b6c,20,0x120bc8,31,15)):
            text=capture_path(text,first,last,f'    set32(c.r[{reg}], 0u + 320u);\n',
                f'c.r[{index}].w[0]-2u<3u',target,cost)
    return text


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    validate(name,text,elf)
    if name=='unit_0004.cpp':
        # 111844's tag copy was local transport scaffolding, never source data.
        for statement in (
            '    c.r[15].sd[0] = static_cast<std::int32_t>(0x00950000u);\n',
            '    set32(c.r[14], c.r[15].w[0] - 19152u);\n',
            '    c.r[15].d[0] = ld64((c.r[15].w[0] - 19152u));\n',
            '    st64((c.r[29].w[0]), c.r[15].d[0]);\n',
            '    c.r[15].d[0] = ld64((c.r[14].w[0] + 8u));\n',
            '    st64((c.r[29].w[0] + 8u), c.r[15].d[0]);\n'):
            part=body(text,0x111844,0x111880)
            if statement not in part:raise ValueError('record source prologue drift')
            text=text.replace(part,part.replace(statement,'',1),1)
        new='\nL_00111900:\n'+'\nL_00111928:\n'
        new+=draw_source('record(c)','c.r[17].w[0]',7)
        new+='''    c.r[16].d[0]=ld64(c.r[29].w[0]+16u);
    c.r[17].d[0]=ld64(c.r[29].w[0]+24u);
    c.r[31].d[0]=ld64(c.r[29].w[0]+32u);
    c.budget-=55;
    {const auto target=c.r[31].w[0];set32(c.r[29],c.r[29].w[0]+48u);c.pc=target;return;}
'''
        text=replace(text,0x111900,0x1119f0,new,(0x111900,0x111928))
        new='\nL_00113FE8:\n'+'    c.budget-=5;\n    [[clang::musttail]] return unit_0005(c,3u,depth);\n'
        text=replace(text,0x113fe8,None,new,(0x113fe8,))
    elif name=='unit_0005.cpp':
        text=replace(text,0x114000,0x114010,'',())
        new='\nL_00114010:\n'+draw_source('quad(c)','c.r[16].w[0]',4)
        new+='''    c.budget-=(ps2::fp::key(ld32(0xa7a78c))?332:98)+10*((ld32(0xa7a784)&1)!=0)+10*((ld32(0xa7a784)&2)!=0);
    goto L_00114720;
'''
        text=replace(text,0x114010,0x11449c,new,(0x114010,))
        text=simple(text,0x11464c,0x114674,0x114720,'mirrored(c)','ld32(c.r[29].w[0]+16u)',3,48,
            '     ps2::at1_system_menu::observe_root_arrow(c,at1_system_page_binding,draw);\n')
        text=simple(text,0x1148ec,0x114914,0x114a04,'sprite(c,ps2::at1_ui_screen::Writer::sprite)','c.r[17].w[0]',0,65,
            '     ps2::at1_text::observe_screen(c,draw);\n'
            '     ps2::at1_texture_labels::draw_source(c,at1_texture_label_binding,draw);\n'
            '     ps2::at1_system_menu::observe_root_sprite(c,at1_system_page_binding,draw);\n')
        text=simple(text,0x114dd8,0x114e00,0x114f18,'sprite(c,ps2::at1_ui_screen::Writer::stretched)','c.r[17].w[0]',1,75,
            '     ps2::at1_texture_labels::draw_stretched_source(c,at1_texture_label_binding,draw);\n'
            '     ps2::at1_system_menu::observe_root_meter(c,at1_system_page_binding,draw);\n')
        new='\nL_00115B3C:\n'+'\nL_00115B64:\n'
        new+=draw_source('sprite(c,ps2::at1_ui_screen::Writer::burst)','c.r[16].w[0]',6)
        new+='''    c.budget-=74+2*(std::int16_t(ld16(c.r[16].w[0]+10u))>=c.r[20].sd[0])+2*(std::int16_t(ld16(c.r[16].w[0]+12u))>=c.r[21].sd[0]);
    goto L_00115C90;
'''
        text=replace(text,0x115b3c,0x115c90,new,(0x115b3c,0x115b64))
        # Every observer now consumes completed source values at emission.
        text=re.sub(r'    ps2::at1_system_menu::observe_root_(?:sprite|meter|arrow)\(c, at1_system_page_binding\);\n','',text)
    else:
        text=tiled(text)
    text=capture_resources(name,text)
    return '#include "at1_ui_screen.hpp"\n#include "at1_widescreen.hpp"\n#include "at1_text_overlay.hpp"\n'+text


def tiled(text):
    # Retain the source's row/column loops, capacity grouping, texture lifetime
    # calls and preemption points. Native vertices replace every tuple store.
    for first,ready,end,setup,budget in (
        (0x12048c,0x1204b8,0x120540,
         '    set32(c.r[19],ld32(ld32(c.r[29].w[0]+36u)+4u)+ld32(c.r[29].w[0]+40u));\n',41),
        (0x12067c,0x1206a8,0x120724,'',38),
        (0x120908,0x120934,0x1209b8,
         '    c.r[14].d[0]=0;\n    if(c.r[19].sd[0]<=0)goto L_001209E8;\n    set32(c.r[12],ld32(c.r[29].w[0]+44u));\n',40),
        (0x120bc8,0x120bf4,0x120c80,
         '    c.r[14].d[0]=0;\n    if(c.r[19].sd[0]<=0)goto L_00120CB0;\n    set32(c.r[12],ld32(c.r[29].w[0]+52u)<<16);\n',42),
    ):
        new=f'\nL_{first:08X}:\n'+f'\nL_{ready:08X}:\n'+setup+f'    c.budget-={budget};\n    goto L_{end:08X};\n'
        text=replace(text,first,end,new,(first,ready))
    old=body(text,0x120570,0x120620)
    cut=old.index('    set32(c.r[23], c.r[23].w[0] + 1u);')
    tail=old[cut:]
    tail=tail.replace('st64((c.r[13].w[0] + 88u), c.r[14].d[0]);','')
    tail=re.sub(r'    \(void\)ps2::at1_widescreen::session\(\)\.party_panel_xyz\([^\n]*\);\n','',tail)
    tail=re.sub(r'    ps2::at1_widescreen::session\(\)\.hud_panel_store\([^\n]*?\);','',tail)
    new='\nL_00120570:\n'+draw_source('tile(c,3u)','0x49d7c8u',8)+tail
    text=text.replace(old,new,1)
    for lo,hi,kind,step in ((0x1209b8,0x1209e8,4,0),(0x120c80,0x120cb0,5,0)):
        old=body(text,lo,hi)
        tail=old[old.index('    c.r[17].d[0] = c.r[17].d[0] + c.r[12].d[0];'):]
        sprite='0x49d7c8u' if kind==4 else 'ld32(ld32(c.r[29].w[0]+36u))'
        new=f'\nL_{lo:08X}:\n'+draw_source(f'tile(c,{kind}u)',sprite,kind+5)+tail
        text=text.replace(old,new,1)
    # The x/y loop state is the native source; byte offsets have no owner.
    text=text.replace('    set32(c.r[13], c.r[23].w[0] << 5);\n','')
    text=text.replace('set32(c.r[13], c.r[23].w[0] << 5);  if (t)','if (t)')
    return text
