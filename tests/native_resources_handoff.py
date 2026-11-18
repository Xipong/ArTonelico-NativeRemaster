"""Owned CPU acceptance + exact source/output freeze + parent-only proposal.
No shared runtime, CMake, build, package, launcher or INI is edited.
"""
from __future__ import annotations
import difflib
import json
from pathlib import Path
import unittest
from datetime import datetime, timezone
import test_native_resources as tests


def proposal():
    P,R=tests.P,tests.B/'runtime-desktop-v2'
    result=[]
    def edit(path,changes,label):
        before=path.read_text();after=before
        for old,new in changes:
            if after.count(old)!=1:raise ValueError('parent proposal anchor drift: '+str(path))
            after=after.replace(old,new,1)
        if path.suffix=='.py':
            import ast
            ast.parse(after,filename=str(path))  # proposal syntax only, not integration acceptance
        result.extend(difflib.unified_diff(before.splitlines(True),after.splitlines(True),fromfile='a/'+label,tofile='b/'+label,n=3))
    edit(R/'CMakeLists.txt',[
        ('        runtime/src/at1_fastboot.cpp\n','        runtime/src/at1_fastboot.cpp\n        runtime/src/at1_native_resources.cpp\n        runtime/src/at1_resource_package.cpp\n        runtime/src/at1_resource_file.cpp\n')], 'runtime/CMakeLists.txt')
    edit(R/'host/main.cpp',[
        ('#include "at1_fastboot.hpp"\n','#include "at1_fastboot.hpp"\n#include "at1_native_resources.hpp"\n'),
        ('        ps2::at1_battle_pointer::set_hooks({\n', '''        // supports_elf above hashes the SAME loaded buffer. Optional fonts
        // are cold-boot-only; state/replay retain original resource loading.
        if (load_path.empty() && ps2::g_options.replay_path.empty()) {
            if (!ps2::at1_native_resources::session().configure(
                    game_dir / "game-data" / "fonts.at1res",
                    ps2::at1_native_resources::kElfSha256, text_error)) {
                std::fprintf(stderr, "[at1-resource] original fallback: %s\\n", text_error.c_str());
            }
        }
        ps2::at1_battle_pointer::set_hooks({
''')], 'runtime/host/main.cpp')
    edit(P/'tools/build_windows.py',[
        ('GAME_DATA_NATIVE_SOURCES = {\n','RESOURCE_NATIVE_SOURCES = {\n    "native/" + name: "runtime/" + ("src/" if name.endswith(".cpp") else "include/") + name\n    for name in ("at1_native_resources.hpp", "at1_native_resources.cpp", "at1_resource_package.hpp", "at1_resource_package.cpp", "at1_resource_file.hpp", "at1_resource_file.cpp")}\nGAME_DATA_NATIVE_SOURCES = {\n'),
        ('    settings = any((runtime / name).exists() or (runtime / name).is_symlink()\n',
         '    resources = any((runtime / name).exists() or (runtime / name).is_symlink()\n                    for name in RESOURCE_NATIVE_SOURCES.values())\n    settings = any((runtime / name).exists() or (runtime / name).is_symlink()\n'),
        ('    if not ru and not hd and not battle and not game_data and not settings:\n',
         '    if not ru and not hd and not battle and not game_data and not resources and not settings:\n'),
        ('               **(GAME_DATA_NATIVE_SOURCES if game_data else {}),\n',
         '               **(GAME_DATA_NATIVE_SOURCES if game_data else {}),\n               **(RESOURCE_NATIVE_SOURCES if resources else {}),\n')], 'project/tools/build_windows.py')
    edit(P/'tools/package_port.py',[
        ("'at1_crafting_pointer', 'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer'):\n",
         "'at1_crafting_pointer', 'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer', 'at1_native_resources'):\n"),
        ("    validate_fonts(args.project, payload)\n", '''    if getattr(args, 'native_resources', None) is not None:
        from build_native_resources import BLOB_SHA256, ELF_SHA256, MAX_BLOB_SIZE
        if not args.player or native.get('elf_sha256') != ELF_SHA256:
            fail('native font slice needs a source-bound retail PLAYER')
        for ext in ('.hpp', '.cpp'):
            key = 'native/at1_native_resources' + ext
            if native.get('canonical_native_sources', {}).get(key) != digest(contained(args.project, key)):
                fail('native font consumer absent/stale in build receipt')
        blob = contained(args.native_resources, 'fonts.at1res')
        if blob.stat().st_size > MAX_BLOB_SIZE or digest(blob) != BLOB_SHA256:
            fail('native nine-font blob binding')
        payload.file(args.native_resources, 'fonts.at1res', 'game-data/fonts.at1res')
        provenance['native_resources'] = {'format': 'at1-native-font-resources-v1',
            'elf_sha256': ELF_SHA256, 'blob': binding(blob),
            'producer': binding(contained(args.project, 'tools/build_native_resources.py'))}
    validate_fonts(args.project, payload)
'''),
        ("    p.add_argument('--game-data', type=Path, help='native PLAYER only: explicitly bundle validated boot.elf/disc.at1pak/manifest.json from the importer; conflicts with --iso')\n",
         "    p.add_argument('--game-data', type=Path, help='native PLAYER only: explicitly bundle validated boot.elf/disc.at1pak/manifest.json from the importer; conflicts with --iso')\n    p.add_argument('--native-resources', type=Path, help='optional imported directory containing fonts.at1res; native PLAYER only')\n")], 'project/tools/package_port.py')
    return ''.join(result)


def main():
    result=unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(tests.NativeResourcesTests))
    if not result.wasSuccessful():raise SystemExit(1)
    out=tests.NativeResourcesTests.out
    e=json.loads((out/'acceptance.json').read_text())
    assets=json.loads((out/'assets.json').read_text())
    (out/'integration-proposal.patch').write_text(proposal())
    freeze={**e['sources'],'tests/native_resources_handoff.py':tests.sha(Path(__file__))}
    for name,digest in freeze.items():
        if tests.sha(tests.P/name)!=digest:raise ValueError('owned source drift: '+name)
    source_rows='\n'.join(f'- `{name}`: `{digest}`' for name,digest in freeze.items())
    rows=['| ordinal | logical TIM2 | bytes | SHA-256 |','|---:|---|---:|---|']
    rows +=[f"| {a['ordinal']} | `{a['logical']}` | {a['decoded_size']} | `{a['sha256']}` |" for a in assets['assets']]
    retained=[p for p in out.rglob('*') if p.is_file() and p.name!='fonts.at1res.corrupt']
    size=sum(p.stat().st_size for p in retained)
    if size>31<<20:raise ValueError('retention budget')
    report=f'''# Native font resource slice: CPU acceptance, не релиз

Freeze UTC: {datetime.now(timezone.utc).isoformat()}

## Реально исполненный consumer

Linux clang18 и Windows llvm-mingw clang22: actual modified AOT producer из
`instrument_resource_units.instrument()` на V16i, не standalone library smoke:
**0x103774 → 0x102298 → 0x100388 → 0x10243c → 0x1024d8 → 0x103784 → 0x1003c0**.
Original caller грузит и освобождает bytes; original allocator/free реально меняют
heap и восстанавливают top chunk. Fallthrough отдельно исполняет original loader,
FP/root index searches и LZR `0x1039c4 → 0x1037bc`.

Pre-prologue admission — явная generated handled/fallthrough ветка, не void
observer с изменением pc. Она создаёт original304-byte frame, вызывает actual
AOT allocator entry69 alignment16/decoded size с настоящим continuation0x10243c,
публикует bytes/out-size и идёт через original restoring epilogue. Host pointers
не возвращаются. Бюджет allocator не сбрасывается, copy имеет bounded work debit;
точная PS2 cycle equivalence не заявляется. Depth-limit suspend/resume, два
pending frames и запрет configure до completion проверены. Guest owns mutable
allocation и original free; host package lifetime не становится guest lifetime.

## Проверено

- 9/9 independent retail TIM2 references byte-identical, включая headers, image,
  CLUT/alpha/geometry. Никаких TIM2 преобразований/рендерера-замены.
- Каждый font: direct loader и actual original load/free caller. Handled
  cache/IO boundary calls **0**, original guest allocator/free исполнены.
- Default disabled, wrong actual boot binding, missing/corrupt file: каждый
  из9 проходит original loader/LZR/allocator/caller/free.
- Explicit `.tm2.lzr` не handled alias: original borrowed member pointer и
  observed out-size43008 сохранены. Unknown name original return0/out-size0.
- Truncated/header/index/name/payload/trailing corrupt guards; preallocation
  span/opcode/name guards не меняют CPU. Postallocation alias/ABI drift fatal,
  не повторная allocation/fallback.
- 8 Python test families; 9 fixture modes на Linux и Windows. Exact compiler,
  binary/source/slice hashes и mode verdicts: `acceptance.json`. Fixture binaries,
  actual modified unit и generated selected translation unit сохранены.

**Evidence boundary:** interrupt bits и cache/IO `unit_0001 entry104` — controlled
boundaries, unknown edges trap. Real caller/loader/root/index/LZR/allocator/free
тела — AOT. Controlled IO trap при любом handled read; fallback получает bounded
FP source bytes. Это zero original disc/cache-path entry у handled calls, не live
CDVD profile и не proof production kernel/real heap initialization. Игра, GPU,
window/input/device не запускались.

## Format/source binding

`game-data/fonts.at1res`: **159008 B**, decoded payload **156864 B**; AT1RES01,
128-byte LE header +9 fixed224-byte records. Сохраняются root ordinal2508/name
`fpack/font.fp`, compressed names/ordinal/sector/size/SHA, logical names,
decoded size/SHA и absolute payload extents. Runtime authenticates full exact
blob SHA before exposing any row. Boot hash должен быть независимо получен из
фактически loaded ELF, не filename/INI/serial.
Producer читает ровно43008 bytes RPK relative sector633430; inner ELF file0x2ff920,
count9. Нет `Source()`, полного RPK/ISO hash/copy или нового аудита2805 ресурсов.

- ELF: `{assets['elf_sha256']}`
- Exact font.fp extent: `{assets['pack_sha256']}`
- Blob: `{assets['blob_sha256']}`
- Input V16i unit0000: `{e['aot_input']['files']['unit_0000.cpp']}`
- Executed modified unit0000: `{tests.sha(out/'unit_0000.resource.cpp')}`
- Original loader body: `{e['aot_input']['loader_sha256']}`
- Original allocator wrapper: `{e['aot_input']['allocator_sha256']}`

{chr(10).join(rows)}

## Parent-only integration / remaining gates

`integration-proposal.patch` **не применён**: minimal diff CMake/build source
validation/optional package/host configure. Roots: project=`{tests.P}`;
runtime=`{tests.B/'runtime-desktop-v2'}`. Staged mirror, compiler, final entrypoint,
source/export binding и integration после freeze принадлежат parent.

1. Stage exact frozen `native/at1_native_resources.{{hpp,cpp}}` в runtime include/src;
   CMake source и canonical source-receipt map — в proposal.
2. Перед final compiler compose наш `instrument_resource_units.py apply --input
   <settled G> --elf <actual ELF> --output <fresh owned G-resource>`. Optional
   snapshot/apply binding. Pins: original loader/allocator bodies, actual ELF/
   opcodes, direct entry69/299/319 и unique labels. Other unit changes вне этих
   bodies отражаются whole-input hashes. Double hook/source drift/overwrite отказ.
3. Parent обязан добавить `at1-resource-instrumentation.json` в existing generated/
   source/export binding checks и required-payload inventory, не разрешить unknown
   receipt механически. Shared verifier/packager tests и full PLAYER compile здесь
   **не выполнены**; proposal сам по себе не закрывает release gates.
4. Host configure после `supports_elf(loaded_bytes)` на том же loaded buffer;
   fixed optional `game-data/fonts.at1res`. State/replay остаются disabled до
   отдельного доказательства. Новый INI/key/отдельный launcher не нужен: route
   public entrypoint и canonical settings не меняется, launcher diff — нулевой.
   Package flag только явно импортирует nine-font blob. Asset bytes не checked-in.
5. Затем parent: coherent Windows PLAYER build + portable/source export tests;
   real initialized heap/threads/lifecycle и isolated game font visual A/B,
   TIM2/CLUT upload/render fidelity/campaign usage. Эти runtime gates не выполнены,
   игрового/GPU/desktop разрешения у lane не было.

Disc/AT1PAK для остальных callers остаётся compatibility fallback. Whole engine,
renderer/IOP/VU/GS/audio native или FPS boost не заявляются. ISO/RPK/HD/settings/
saves/frozen releases не менялись. Нет SDK installs, paid routes или Hermes/global
skill edits. SDK0644 вызван через PowerShell без chmod/copy; TEMP/TMP owned.
Ранний Windows harness permission failure исправлен до actual Windows PASS.

## Owned source freeze

{source_rows}

Retained до report/freeze: {size} B; лимит32MiB соблюдён. Disposable compiler/
generated tree удаляется agent-storage; parent дальше интегрирует этот snapshot.
'''
    (out/'report.md').write_text(report)
    outputs={str(p.relative_to(out)):tests.sha(p) for p in out.rglob('*') if p.is_file() and p.name!='fonts.at1res.corrupt'}
    (out/'freeze.json').write_text(json.dumps(dict(format='at1-native-resource-slice-freeze-v1',sources=freeze,outputs=outputs,integration='parent-only; proposal not applied'),indent=2)+'\n')
    print('NATIVE RESOURCE SLICE FREEZE',json.dumps(outputs,sort_keys=True))


if __name__=='__main__':main()
