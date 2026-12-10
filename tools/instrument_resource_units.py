#!/usr/bin/env python3
"""Bind logical resource loading in fresh retail AOT output.

No runtime dispatch observer and no host allocator. Enter the original loader
frame, invoke real AOT allocator unit_0000 entry69 (0x100388), then resume at
original 0x10243c. Pending frame survives normal depth/budget unwinds. Native
completion explicitly skips read/decode into the original restoring epilogue.
The mounted archive owns ordinary logical loads. The general LZR token loops are
replaced by their native owner, including serialized partial-run resumes.
Parent owns build/export.
"""
from __future__ import annotations
from pathlib import Path
import re
import resource_profile as profiles
import instrument_room_objects as room_objects
import instrument_room_geometry as room_geometry
import instrument_room_tick as room_tick
import instrument_field_rooms as field_rooms
import instrument_battle_targets as battle_targets
import instrument_battle_initiative as battle_initiative
import instrument_battle_admission as battle_admission
import instrument_battle_effect_identity as battle_effect_identity
from aot_stage import file_hashes, load_binding, plain_path, read_inputs, retire_dispatch_entries, sha, source_sites

PROFILE = profiles.load_profile()
LOADER = PROFILE['loader']
OWNER = LOADER['owner']
LOADER_SHA256 = LOADER['loader_sha256']
ALLOCATOR_SHA256 = LOADER['allocator_sha256']
from instrument_scene_units import (
    QMAP_OWNER, QMAP_SPANS, instrument_qmap_atlas, QMAP_FIELD_BASIS, instrument_qmap_field_basis,
    validate_qmap_field_projection, QMAP_FIELD_OWNER, block,

)




# Wallet setter and both independent shop sale continuations in SLPS-25604.
LEAF_TRANSACTIONS = {
    'unit_006F.cpp': (0x2bfcfc, 0x2bfd50, 'c4111740cc06b2308974a5d5fe41744954d956e47a9521885e0cf822255f7ed5'),
    'unit_0077.cpp': (0x2dd2d0, 0x2dd310, '241fa7ce8037a2202b7218ad60e88b1612070a337af2062d14604ff3a77255d7'),
    'unit_0078.cpp': (0x2e35dc, 0x2e361c, '7b45d86228f6485e3dab72b3b4e9bbf449f14775f5e1af8c91ea85f54bf22cdf'),
}




EVENT_VM_OWNER = 'unit_0025.cpp'
def replace_bound_span(text, unit, lo, hi, replacement, *public_entries):
    original = block(text, lo, hi)
    labels = set(re.findall(r'^L_([0-9A-F]{8}):', original, re.M))
    retired = labels - {f'{pc:08X}' for pc in public_entries}
    return retire_dispatch_entries(text.replace(original, replacement, 1), unit, retired)






ARCHIVE_SPANS = (
    (0x102684, 0x102748, '993939d33fee427569b052dfa6c38b3b018c0a61d973271f0c4d2328b7c10448',
     '52e3f53f6e33ee181540e84a8576fd8b9872e80bb29d4a97448b12dbaa7020da'),
    (0x102610, 0x102684, '9fa65b4c747ffac396d080a293c711054dcaff661dd6f6bac5b8d5b402e5c2b4',
     '1eef4ef65d4d913a787284fbd0558746442d1e55b1da1c2340a4c48024c9e536'),
    (0x1027C8, 0x1028B8, '6d0a5141d793dc44fa647daaff9e2c4f4ef19c28d4b5f98c5ba6b4e07ae54270',
     'ee4f04cd0d3d2ea5071362c2d4c01f2ec5329b9fe88abb9d87f7e9152e93a266'),
    (0x1028B8, 0x102944, '0769ba2b104fde25e8658c6d5786ec21f2f2898b94d4bb5d2a6861aa73cd0cf8',
     '1590aad1093fe5e25282acf59b385cfafb9018b1caf50162006fdf1ecaf4492c'),
    (0x102944, 0x102978, 'aa0d3f0537feaf206f02e3c02df4f16204e4c00849b929904ae826b42fed0fc9',
     '35328446e6aca19296e813b321da5ebb932f1c4214f320f0e4202e4b99a238d7'),
    (0x102978, 0x1029F0, '99f9f04564cf0b0f981d88c518c3e52a925070b7b8c1380313ae2e4979893877',
     'ff80a7d2c0dc5451bedab7d9cc11f569ae78abd44800ee8527f8926a629b6f42'),
    (0x1029F0, 0x102A1C, '3450ad41b18ebaf3fcda83138e21770b037df43c4fec1e30408f509f77e030dc',
     '4fd85fa2899ee7716545fc0acdc5c52ed7afacb020c648607e558c094a3e254e'),
    (0x102A1C, 0x102C0C, '8afbb813236a884d28a1f63aa0fc351dfd7fad42cdb15262e3dfdae68bd539b8',
     '8142e4012a890af15107243d185c96430d8495ea2512090b6d4571830dca202f'),
    (0x102C0C, 0x102EF8, 'ce86ffee2dd78209620e3f93e5948e52e10926d63b17dabd2ff35ddb3a0f218c',
     'b44e8493adc40d2a670fa7454ba3193fc66060d20f2e37902e5f046e51e64a62'),
    (0x10301C, 0x103774, '793db9ae9400e1f21eec518f07e432f42e188677882ba9015d07b6041961afb6',
     'c64e267620d05740e7e4e688eb3c58ab1ebe218c34166e491f610521f45c6926'),
)


def validate_archive(text, image):
    for lo, hi, source_sha, code_sha in ARCHIVE_SPANS:
        if sha(image.read(lo, hi - lo)) != code_sha:
            raise ValueError(f'native archive source drift at {lo:08X}')
    for pc, word in ((0x102584, 0x0c040a87), (0x102a68, 0x0c0413ed),
                     (0x106aa0, 0x0c040a2e), (0x2b8a80, 0x0c040a2e), (0x2cec04, 0x0c040a2e),
                     (0x105048, 0x0c040a7c), (0x105ae0, 0x0c040a7c),
                     (0x10cac8, 0x0c0408a6), (0x10cacc, 0x03a0282d),
                     # CRI file handle initialization and the transfer-limit argument.
                     (0x39c698, 0x24020200), (0x39c6bc, 0xae02002c), (0x39ce5c, 0x8e05002c)):
        if image.u32(pc) != word:
            raise ValueError(f'native archive caller drift at {pc:08X}')










def validate(files, elf):
    data = plain_path(elf).read_bytes()
    # Portable raw-translation qualification owns its full inventory. The native
    # compiler already binds that inventory once before composing source edits.
    return {**input_binding(files, data, profiles.validate_elf(data, PROFILE)),
            'files': file_hashes(files)}


def input_binding(files, data, image):
    if profiles.load_profile()!=PROFILE:
        raise ValueError('resource profile changed; reload instrumenter')
    profiles.validate_manifest(Path(__file__).resolve().parents[1])
    loader_labels = (LOADER['loader_start'], LOADER['continuation'], LOADER['epilogue'], 0x1037f0, 0x1039ac)
    labels = {pc: f'L_{pc:08X}:\n'.encode() for pc in loader_labels}
    sites = source_sites({name: body for name, body in files.items() if name.endswith('.cpp')}, labels.values())
    validate_archive(files[OWNER].decode(), image)
    for unit in room_objects.SPANS:
        room_objects.instrument_unit(files[unit].decode(), unit, image)
    room_tick.validate(files, image)
    room_geometry.validate(files, image)
    text = files[OWNER].decode('utf-8')
    instrument_qmap_atlas(files[QMAP_OWNER].decode(), image)
    validate_qmap_field_projection(files['unit_002B.cpp'].decode(),image)
    instrument_qmap_field_basis(files[QMAP_FIELD_OWNER].decode(),image)
    for owner in field_rooms.SPANS:
        field_rooms.verify(files[owner].decode(),owner,image)
    field_rooms.verify_stage_material(files['unit_0016.cpp'].decode(),image)
    field_rooms.verify_room_material(files,image)
    battle_targets.verify(files, image)
    battle_initiative.verify(files, image)
    battle_admission.verify(files, image)
    battle_effect_identity.verify(files, image)
    # Dialogue actor-position and script secondary-key consumers remain real JALs.
    for caller, word in ((0x13e610, 0x0c06bc41), (0x13f048, 0x0c06bc41), (0x1935a0, 0x0c06bc53)):
        if image.u32(caller) != word:
            raise ValueError('native scene registry caller drift')
    for pc, entry in ((LOADER['loader_start'],LOADER['loader_entry']),
                      (LOADER['allocator_start'],LOADER['allocator_entry']),
                      (LOADER['continuation'],LOADER['continuation_entry'])):
        # Actual entry numbers are part of the generated call/depth contract.
        if text.count(f'case {entry}u: goto L_{pc:08X};')!=1:
            raise ValueError('resource direct-entry mapping drift')
    for pc, entry in ((0x1037bc,516), (0x1037f0,517), (0x1038c8,518),
                      (0x103900,519), (0x103904,520), (0x10394c,521),
                      (0x103974,522), (0x1039c4,523), (0x103a4c,525), (0x103a80,526)):
        if text.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('LZR direct-entry mapping drift')
    if any(len(sites[labels[pc]]) != 1 for pc in loader_labels):
        raise ValueError('duplicate resource label across units')
    return dict(format='at1-resource-aot-input-v1',elf_sha256=PROFILE['elf_sha256'],
        loader_sha256=LOADER_SHA256,
        allocator_sha256=ALLOCATOR_SHA256,
        qmap_field_basis={'aot_sha256':QMAP_FIELD_BASIS[2], 'elf_sha256':QMAP_FIELD_BASIS[3]},
        qmap_atlas={f'{lo:08X}': {'aot_sha256':aot, 'elf_sha256':code} for lo, _, _, aot, code in QMAP_SPANS},
        archive={f'{lo:08X}': {'aot_sha256': aot, 'elf_sha256': code} for lo, _, aot, code in ARCHIVE_SPANS},
        resource_profile_sha256=sha(profiles.DEFAULT_PROFILE.read_bytes()))




RESOURCE_HOOKS = {f"{LOADER['loader_start']:08X}":'select the installed logical resource or active package before the real allocation',
    f"{LOADER['continuation']:08X}":'actual guest allocator completion -> original epilogue '+f"{LOADER['epilogue']:08X}",
    '001963F4':'require the staged Misha in the party for the Hotaru lost-Shurelia scene',
    '002EDC10': 'remember whether a Talk Matter was selected without indexing beyond the rest frame',
    **{f'{pc:08X}': 'settle Leaf against the retail wallet limit' for pc, _, _ in LEAF_TRANSACTIONS.values()},
    '00195D4C':'named PC event file size for the original campaign allocator',
    '00195D74':'publish native dialogue, choices and commands from the installed EVD catalog',
    '00102610':'lookup installed archive members by name',
    '00102684':'resolve FP members by their first authored directory entry',
    '00102A70':'publish the native whole-member read into the admitted retail borrower',
    '001028D0':'observe named archive completion at the game update point',
    '00102944':'finish named archive jobs at the blocking game boundary',
    '001037F0':'native LZR token engine and serialized partial-run continuations; original diagnostic/epilogue retained',
    '00103A4C':'LZR allocation failure returns without writing output',
    '0033EF60':'source-owned color/depth surfaces and explicit draw/present bank; complete display MMIO and GIF publisher retired',
    **{f'{lo:08X}':'native field actor membership, source callback ordering and registration lifetime'
       for lo in (0x1ab3ac, 0x1aed48, 0x1aee1c)},
    **{f'{pc:08X}':'first matching actor in native registration order' for pc in (0x1af104, 0x1af14c)},
    '001C7934':'native NPC interaction search and action setup after original room-trigger priority',
    '001D3674':'record a new combatant for an automatically assigned effect row',
    '001D3700':'record a new combatant for a script-assigned effect row',
    '001E192C':'complete the admitted battle action for the same actor across roster replacement',
    '00213CE0':'keep the scheduled effect recipient across synchronous combatant replacement',
    '002161D4':'keep the summoner when selecting and issuing additional reinforcements',
    '001E3C00':'reserve reward eligibility excludes actors already awarded for battle participation',
    '001E1B5C':'native battle target lists, selection, committed effects and target plan lifetime',
    '001E7710':'native battle initiative, turn admission, forced actions and turn display state',
    '001E7A84':'observe the authored Reyvateil interrupt through native turn admission',
    '00128728':'source actor part completion and serialized submission advance',
    '00127ABC':'serialized source actor phase initialization before the original prologue',
    '00127CA4':'retained field HSE actor pose or ordered texture continuation before projection',
    '00127EE0':'ordered resident actor submission after original material callbacks',
    '00127EFC':'serialized actor submission continuation after material publication',
    '0015C000':'native Qmap sprite continuation owner; no projected scratch or packet geometry',
    **{pc:'persistent Qmap local geometry and GPU projection with original material continuations'
       for pc in ('0015C33C','0015CAD0','0015D184','0015D848')},
    '0015F730':'source Qmap scene traversal and preserved game callbacks',
    '001AFBA8':'publish field rooms at completion of authored loading',
    '001AFC28':'retire field rooms with their actual allocations',
    '001B03AC':'ordered field membership feeds the shared depth queue',
    '001B04CC':'group and subgroup events update native room activation',
    '001B0590':'spatial room appearance updates include inactive objects',
    '00160E74':'compiled offscreen field appearance and material state effects',
    '001DC27C':'retire previous stage environment before rebuilding its source',
    '001DCC88':'publish stage layers, visual floor and decor at completed import',
    '0019F730':'publish native collision field after authored base cells and room overlays are complete',
    '001964E0':'keep the missing guardian reachable after a recorded one-ring chapel failure',
    '00196E6C':'resolve the Don Leon school predicate at its level-five dive node',
    '001A6668':'native support under the actor footprint using the resolved collision field',
    '001A3B4C':'native field movement through ordered terrain, actor and room-object contacts',
    '001A6F50':'retire layer covering loop used only by the replaced support query',
    '001B2DA8':'select active room-object slots and build the native room volume index',
    '001B0B04':'retire active room membership and spatial coverage after gameplay teardown',
    '001AEDB8':'clear native active room membership at a field reset',
    '001B0DCC':'select work-bearing room slots and advance the ambient timer queue',
    '001BAE6C':'admit attached state, movement and specialized visual stages in authored order',
    '001B8F18':'construct native room geometry from the 52-byte authored record',
    '001C3710':'save room extents for the suspending one-object script operation',
    '001C4010':'save both room extents for the suspending two-object script operation',
    '001BAED8':'publish spatial coverage after movement commits both horizontal axes',
    '001BAC20':'publish both scripted door extents before the visual callbacks',
    '001BD878':'publish spatial coverage after a scripted room object translation',
    '001BCA88':'query actor clearance against native room geometry',
    '001BD1F8':'query obstruction against native room geometry',
    **{f'{pc:08X}':'query room-volume candidates in the authored interaction cell'
       for pc, _ in room_objects.INTERACTION_CELLS},
    **{f'{pc:08X}':'query spatial candidates before the authored room callback'
       for pc, *_ in room_objects.SCRIPT_VOLUME_QUERIES},
    '003DBF5C':'retire native room and stage ownership at SDK allocation free before coalescing',
    '00342308':'exact battle camera world pose publication after original look-at constructor',
    '001B248C':'opt-in source actor and camera observation begin',
    '001B24B0':'opt-in source actor and camera observation completion',
    **{f'{pc:08X}': 'native Event VM branch result or label resolution'
       for pc in (0x190434, 0x192488, 0x1925EC, 0x194650, 0x1946A4, 0x19475C,
                  0x194D44, 0x195B10, 0x195BB8, 0x196150)},
    '001951A0': 'resume the active native event after a game-service return or scheduler yield',
    '0018C110': 'retire guest EVD wait dispatch and move its latch into the event context',
    '0018B828': 'apply native event overlay phases at authored world update positions',
    '001988BC': 'retire guest mode polling with native author notifications'}





def transform(stage, elf, *, runtime=None):
    files = stage.inputs
    project=Path(__file__).resolve().parents[1]
    adapter_sources = profiles.adapter_sources(project, runtime)
    elf = plain_path(elf)
    data = elf.read_bytes()
    image = profiles.validate_elf(data, PROFILE)
    actual = input_binding(files, data, image)
    allocator_unit = Path(OWNER).stem
    transformed=dict(files)
    transformed[QMAP_FIELD_OWNER]=instrument_qmap_field_basis(files[QMAP_FIELD_OWNER].decode()).encode()
    for owner in field_rooms.SPANS:
        transformed[owner]=field_rooms.instrument(
            transformed[owner].decode(),owner,verify_text=False).encode()
    transformed[QMAP_OWNER]=instrument_qmap_atlas(files[QMAP_OWNER].decode()).encode()
    for unit in room_objects.SPANS:
        transformed[unit] = room_objects.instrument_unit(transformed[unit].decode(), unit, image).encode()
    for unit in room_tick.SPANS:
        transformed[unit] = room_tick.instrument_unit(transformed[unit].decode(), unit).encode()
    for unit in room_geometry.SPANS:
        transformed[unit] = room_geometry.instrument_unit(transformed[unit].decode(), unit).encode()
    for unit in battle_targets.SPANS:
        transformed[unit] = battle_targets.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_initiative.UNITS:
        transformed[unit] = battle_initiative.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_admission.SPANS:
        transformed[unit] = battle_admission.instrument(transformed[unit].decode(), unit).encode()
    for unit in battle_effect_identity.SPANS:
        transformed[unit] = battle_effect_identity.instrument(transformed[unit].decode(), unit).encode()
    receipt=dict(format='at1-resource-aot-output-v2',input=actual,
        instrumenter_sha256=sha(Path(__file__).read_bytes()),
        adapter_sources=adapter_sources,
        assets={name: sha(transformed[name]) for name in (
            'at1_pack_members.hpp', 'at1_resource_binding.hpp', 'at1_display_bindings.hpp',
            'at1_field_coverage_bindings.hpp')},
        hooks=RESOURCE_HOOKS,
        allocator={'pc':f"{LOADER['allocator_start']:08X}",'unit':allocator_unit,
                   'entry':LOADER['allocator_entry'],'continuation':f"{LOADER['continuation']:08X}"},
        scope='manifest-bound logical TIM2, complete native LZR token execution, source-owned display and HiP image resources, live actor geometry and scene queries, item effect state, event stream preparation and native strlen/memset loops; original CPU allocation, preemption checkpoints and raw .lzr ownership retained')
    if profiles.adapter_sources(project, runtime)!=adapter_sources:
        raise ValueError('resource manifest/source changed while binding')
    if plain_path(elf).read_bytes() != data:
        raise ValueError('resource ELF changed during instrumentation')
    return stage.publish(transformed, receipt)
