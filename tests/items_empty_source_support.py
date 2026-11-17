"""Pinned original empty-list init/selector and result wrappers for CPU fixtures."""
import hashlib,re
import test_native_items_pointer as src

def attach(bodies,endpoints,raw):
 u={n:(raw/f'unit_{n}.cpp').read_text() for n in ('0007','0010','0071','0086')}
 for n,text in u.items():
  expected=src.PINS.get(n,'025e5298d85a08606cf6e3f0328bbfc9ef2f48b95f00904ab1bab966055b3006')
  assert hashlib.sha256(text.encode()).hexdigest()==expected, f'original unit{n} drift'
 specs=[('empty_show','0010',0x1427a8,0x142870),('selector_dimensions','0007',0x11f3fc,0x11f420),('selector_fill','0007',0x11f420,0x11f540),('selector_clear','0007',0x11f3d0,0x11f3fc),('scroll_setup','0010',0x142c4c,0x142ca8),('scroll_init','0010',0x142058,0x1420e0),('scroll_position','0010',0x1420e0,0x1420e8),('list_input','0010',0x142294,0x142338),('list_enable','0010',0x14302c,0x14305c),('items_list_input','0086',0x31add8,0x31adf4),('items_tick','0071',0x2c48ec,0x2c492c)]
 for name,n,a,b in specs:bodies+=src.wrap(name,src.part(u[n],a,b))
 bodies+=src.wrap('exit_branch',src.part(u['0071'],0x2c4efc,0x2c4f38)+src.part(u['0071'],0x2c5130,0x2c514c))
 declarations=''.join(f'void {name}(Cpu&,unsigned,unsigned);\n' for name,_,_,_ in specs)+'void input_native(Cpu&,unsigned,unsigned);\n'
 endpoints=declarations+endpoints
 def inject(unit,body):
  nonlocal endpoints
  pattern=r'(void '+unit+r'\(Cpu\s*&c,unsigned e,unsigned(?: d)?\)\s*\{)'
  # Every fixture dispatcher uses d for paths which call original source.
  m=re.search(pattern,endpoints);assert m,unit
  signature=m.group(1).replace('unsigned){','unsigned d){').replace('unsigned) {','unsigned d) {')
  endpoints=endpoints[:m.start()]+signature+body+endpoints[m.end():]
 inject('unit_0007','if(e==135){input_native(c,0,d);return;}if(e==160){selector_dimensions(c,0,d);return;}if(e==162){selector_fill(c,0,d);return;}if(e==158){selector_clear(c,0,d);return;}if(e==77){c.pc=c.r[31].w[0];return;}')
 inject('unit_0010','if(e==221){list_input(c,0,d);return;}if(e==289){list_enable(c,0,d);return;}if(e==268){scroll_setup(c,0,d);return;}if(e==206){scroll_init(c,0,d);return;}if(e==209){scroll_position(c,0,d);return;}')
 inject('unit_0006','if(e==114){c.pc=c.r[31].w[0];return;}')
 inject('unit_0071','if(e==54||e==236){c.pc=c.r[31].w[0];return;}')
 endpoints+='\nvoid unit_0086(Cpu&c,unsigned e,unsigned d){check(e==319,"original list input wrapper");items_list_input(c,0,d);}\n'
 return bodies,endpoints
