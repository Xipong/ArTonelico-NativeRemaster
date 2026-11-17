"""Pinned complete original ADX history snapshot/restore call chain."""
from pathlib import Path
import hashlib
RANGES=[('00A8', 3810968, 3810992, 298, '6b5a0e88dc4e8e3aa5b3fce81c7481e5d1c0ac85a68ea679bc6ef57d3ef4a3ad', 'b72b12226ed73d3dee5896ba4cbb2ce9dcede5542d3bc04bbab24eec83b5cce3'), ('00A8', 3810992, 3811016, 299, '635e0410cdbba579253f6edd75c93cf4f7dc3d8b2b52ca51842e0f0186345292', '258fd4e8c35543e459fdb195b02f46181a6081d87f533e107014c6f6cb8c2b83'), ('00A6', 3771776, 3771840, 74, '60f48eb1faf5de703813bdcdce0525cfd2d1d56ea5744c500416df081bb1265e', 'f661209965babe41f16f6303356cc4cc98fbf8910c9d65a19fcd6868987ea5e4'), ('00A6', 3771840, 3771904, 76, 'a53c9bf124fd79278285d234f59b56c3d72efcca427401828f33c05302a424f3', 'd6bae64857308b912cce37a933f26648f5f3518f2c26bf291836e23494ce97e2'), ('00AA', 3850160, 3850200, 531, '01c18ad3e63fc76b742d116b27126217d9dbfe88f30b3cb6bb3df5613dc3a6f4', '30d2afb3f087c684159018f9f7379bbb4953868aa82383bc1dc19a8e6173c077'), ('00AA', 3850200, 3850240, 532, '0acdbc6e01797537e1ff79fa5f2b82749e20a9bb490766465afe9bf2cccefa4f', '24db00dbfae3f1e850f07ca6b83ed42bca157c7890988391f36416c455598c70'), ('00AB', 3850240, 3850256, 1, '615a26b59271d688bece316224671e8fdc82c8f1691d1e14d4cbf64bedf7cc73', '0004aa877f1f2e3639f7ad2345b2d61bb68793e51511301e9c7fa1d16ffdd37f'), ('00AB', 3850256, 3850288, 2, '8bd7f0280feaa8f1215eac4b90b95f45f41585a3efb2638e574a92172b78f11a', 'df1bc5c5406cc03d2ea664f1f5513c49ee68a359709bc66d34d2588b23b7559c')]
def extract_history(raw,elf,out,base='proof'):
 data=Path(elf).read_bytes()
 if hashlib.sha256(data).hexdigest()!='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15':raise ValueError('unsupported ELF')
 code='namespace history_original {using namespace '+base+';using '+base+'::ld16;using '+base+'::ld32;using '+base+'::ld64;using '+base+'::st16;using '+base+'::st64;constexpr unsigned kMaxDepth=64,kUnwind=1;\n'
 for unit in ('00A8','00A6','00AA','00AB'):code+='void unit_'+unit+'(Cpu&,unsigned,unsigned);\n'
 for unit in ('00A8','00A6','00AA','00AB'):
  parts=[];dispatch=''
  for u,start,end,entry,source_hash,elf_hash in RANGES:
   if u!=unit:continue
   text=(Path(raw)/('unit_'+u+'.cpp')).read_text();a=text.index(f'L_{start:08X}:\n');b=text.find(f'L_{(0x3a2720 if end==0x3a26c8 else end):08X}:\n',a)
   if b<0:b=text.index('\n}\n',a)
   body=text[a:b]
   if hashlib.sha256(body.encode()).hexdigest()!=source_hash or hashlib.sha256(data[start-0xff000:end-0xff000]).hexdigest()!=elf_hash:raise ValueError('history source drift')
   parts.append(body.replace('[[clang::musttail]] ',''));dispatch+=f'case {entry}:goto L_{start:08X};'
  code+='void unit_'+unit+'(Cpu&c,unsigned entry,unsigned depth){switch(entry){'+dispatch+'default:throw std::runtime_error("unknown history entry");}\n'+''.join(parts)+'}\n'
 Path(out).write_text(code+'}\n')
