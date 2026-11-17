"""Dormant diagnostic model lifecycle seams, not DMA/render admission."""
import hashlib
import re
SPANS = {'unit_000F.cpp': [(1297224, 1297432, 'fc32d01548c292b558b803612409b6e64ad8af27c3090d53dbcc3998543acd60', '92668cff78ad4df0aa5750de9fa7e48c536fb781235fc13a2b99a42b456262a8')], 'unit_0087.cpp': [(3266064, 3266564, 'f825e31f87c0fae07a740d8c369df86ae10ee3874a1b08ce63ba578a278e43b0', '053ab0790952ac6085b035b5dd8ed4189789b5077b8c671222a851ee1cf26bdd')], 'unit_0088.cpp': [(3277532, 3277676, '0f919819c4613cb4815cb2a14888bd2b39e23aebe437027be8457b1d2e1804d3', '6558eac6889b782fdf4189df960482cd50effcfe55e296caae6dd3b9a396e74d')], 'unit_0013.cpp': [(1372132, 1372492, 'c7bef0fff7b72cf8ccda20159e6f9692b668454c4a12a63f7bd581af76fa8d23', '0e0ee032b712d18b8db0a87105a4d9169c9e3b4bb533fae3afc0b1a05bc10523'), (1373244, 1373372, 'f5ffb734a1fc5925a2d95acc7e2f120ebbbbcd1ce5253ad5acfec0b98dbc504d', 'ee1c0af181ceef84cdefdb4bce685252b56ef094e85d58fde619ab9436bc338a'), (1375656, 1375772, '22796d32d87a97ef3787a7d46111c82a1e19a162a062c7d67b5a7426043f446d', '078ac9338a2f9ffa2cf8af5eaa2a9633d6d5a9eeaa7f2db57dec3e41e7d46115')], 'unit_0076.cpp': [(2996976, 2997152, '65fc4c718c6902f3e4d5e4da375c5152a57436f7a932588a85a1d8799a6737e5', '4a2e019b5be614db7e47839d0f013d29401bec48c30eed3cd808acebed9541e4')], 'unit_0077.cpp': [(3003528, 3004124, 'a00522194156e6a0eaf694d42a1c4464aedd758ad9e52c13486b4e807fd7a2fa', '22cefdf032a2543d1f6b04336b2e9654fdb6db7067eeedc739c00fea76b51e8a')], 'unit_0000.cpp': [(1049536, 1049592, '676f4cdcb5cd6571c9d0129131e4e4f800c5fcd78eb09c4ca01a6f3af4a06cbd', '56c0c6318f1bc5c32b28604359efc6220863656e918aa43cc3bf4d6cad5aabd7')]}
SITES = {
 'unit_000F.cpp':{},'unit_0087.cpp':{},'unit_0088.cpp':{},
 'unit_0013.cpp':{0x14efe4:'reset_begin',0x14f0d4:'loaded',0x14f4a0:'ready',0x14fda8:'retire'},
 'unit_0076.cpp':{0x2dbaf0:'init_begin',0x2dbb60:'init_complete',0x2dbb7c:'shop_retire'},
 'unit_0077.cpp':{0x2dd488:'root_begin',0x2dd6c0:'root_end'},
 'unit_0000.cpp':{0x1003c0:'freed'},
}
HEADER='#include "at1_model_resource_hooks.hpp"\n'
def block(source,lo,hi):
 a,b=f'L_{lo:08X}:\n',f'L_{hi:08X}:\n'
 if source.count(a)!=1 or source.count(b)!=1 or source.index(a)>=source.index(b):raise ValueError('model lifecycle boundary drift')
 return source[source.index(a):source.index(b)]
def validation_body(source,owner,lo,hi):
 text=block(source,lo,hi)
 if owner=='unit_0077.cpp':
  # Production order is Recipe -> Menu -> resource. Strip only the exact
  # reviewed same-PC observer prefix; retain every original instruction.
  for pc in (0x2dd488,0x2dd4f8,0x2dd6c0):
   label=f'L_{pc:08X}:\n'
   menu=f'    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x{pc:08X}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
   shop=f'    ps2::at1_desktop_pointer::session().shop_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
   for hook in (menu,shop):
    if hook in text:
     if text.count(hook)!=1 or text.count(label+hook)!=1:raise ValueError('model prior observer placement drift')
     text=text.replace(label+hook,label,1)
 return text
def validate(source,owner):
 for lo,hi,aot,_ in SPANS[owner]:
  if hashlib.sha256(validation_body(source,owner,lo,hi).encode()).hexdigest()!=aot:raise ValueError('model lifecycle complete source drift')
def instrument(source,owner):
 if 'at1_model_resource_hooks' in source:raise ValueError('model lifecycle already instrumented')
 validate(source,owner)
 if not SITES[owner]:return source
 for pc,call in SITES[owner].items():
  a=f'L_{pc:08X}:\n'
  if source.count(a)!=1:raise ValueError('model lifecycle label drift')
  source=source.replace(a,a+f'    ps2::at1_model_resource_hooks::{call}(c);\n',1)
 return HEADER+source
def strip(source,owner):
 if not SITES[owner]:return source
 if source.count(HEADER)!=1:raise ValueError('model lifecycle include drift')
 source=source.replace(HEADER,'',1)
 for pc,call in SITES[owner].items():
  a=f'L_{pc:08X}:\n';hook=f'    ps2::at1_model_resource_hooks::{call}(c);\n'
  # A later reviewed Shop observer may precede this hook at the same label.
  prefix=f'    ps2::at1_desktop_pointer::session().shop_observe(c, 0x{pc:x}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
  anchors=[a+hook,a+prefix+hook]
  hits=[v for v in anchors if source.count(v)==1]
  if source.count(hook)!=1 or len(hits)!=1:raise ValueError('model lifecycle inverse seam drift')
  source=source.replace(hits[0],hits[0].replace(hook,''),1)
 return source
def inverse(source,owner):
 source=strip(source,owner)
 validate(source,owner)
 return source
