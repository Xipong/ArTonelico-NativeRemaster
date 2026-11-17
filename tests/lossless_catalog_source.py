"""Strictly reconstruct the original catalog for extraction/ABI migration tests."""
from pathlib import Path

def restore_manifest(root):
 runtime=Path(root)/'upstream/runtime/runtime/src/iop'
 cpp=(runtime/'native_lossless_music.cpp').read_text()
 module=(runtime/'native_lossless_manifest.inc').read_text()
 prefix='// Bounded manifest helpers; private to the original catalog TU.\nnamespace {\n'
 separator='}\n// Transactional catalog admission; same owner and revision.\n'
 if not module.startswith(prefix) or module.count(separator)!=1:
  raise ValueError('manifest module framing drift')
 helpers,method=module[len(prefix):].split(separator)
 marker='#include "native_lossless_manifest.inc"\n';reader='#include "native_lossless_reader.inc"\n'
 if cpp.count(marker)!=1 or cpp.count(reader)!=1:
  raise ValueError('catalog fragment inventory drift')
 return cpp.replace(marker,method,1).replace(reader,helpers+reader,1)

def expanded_catalog(root):
 runtime=Path(root)/'upstream/runtime/runtime/src/iop'
 cpp=restore_manifest(root);marker='#include "native_lossless_reader.inc"\n'
 if cpp.count(marker)!=1:raise ValueError('reader fragment inventory drift')
 return cpp.replace(marker,(runtime/'native_lossless_reader.inc').read_text(),1)
