"""Apply the remaining battle adapters and publish the resource receipt."""
from pathlib import Path

import instrument_battle_admission as admission
import instrument_battle_effect_identity as effects
import instrument_battle_initiative as initiative
import instrument_battle_targets as targets
import resource_profile as profiles
from aot_stage import plain_path, sha
from native_field_plan import INTERACTION_CELLS, SCRIPT_VOLUME_QUERIES


PROFILE = profiles.load_profile()
LOADER = PROFILE['loader']

# These are the public feature addresses checked by the archive verifier. The
# nested native plan holds the actual instruction operands and continuations.
RESOURCE_HOOKS = {f"{LOADER['loader_start']:08X}":'select the installed logical resource or active package before the real allocation',
    f"{LOADER['continuation']:08X}":'actual guest allocator completion -> original epilogue '+f"{LOADER['epilogue']:08X}",
    '001963F4':'require the staged Misha in the party for the Hotaru lost-Shurelia scene',
    '002EDC10': 'remember whether a Talk Matter was selected without indexing beyond the rest frame',
    **{f'{pc:08X}': 'settle Leaf against the retail wallet limit' for pc in (0x2bfcfc, 0x2dd2d0, 0x2e35dc)},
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
       for pc, _ in INTERACTION_CELLS},
    **{f'{pc:08X}':'query spatial candidates before the authored room callback'
       for pc, *_ in SCRIPT_VOLUME_QUERIES},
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
    project = Path(__file__).resolve().parents[1]
    adapters = profiles.adapter_sources(project, runtime)
    if profiles.load_profile() != PROFILE:
        raise ValueError('resource profile changed during compilation')

    # The compiler authenticates the entire ELF, replays raw translation, and
    # checks every source file again before publication. Retain the explicit
    # bootstrap contract for the loader, allocator and partial LZR resumes.
    text = stage.inputs[LOADER['owner']]
    for pc, entry in (
            (LOADER['loader_start'], LOADER['loader_entry']),
            (LOADER['allocator_start'], LOADER['allocator_entry']),
            (LOADER['continuation'], LOADER['continuation_entry']),
            (0x1037bc, 516), (0x1037f0, 517), (0x1038c8, 518), (0x103900, 519),
            (0x103904, 520), (0x10394c, 521), (0x103974, 522), (0x1039c4, 523),
            (0x103a4c, 525), (0x103a80, 526)):
        if text.count(f'case {entry}u: goto L_{pc:08X};'.encode()) != 1:
            raise ValueError(f'resource direct-entry mapping drift at {pc:08X}')

    transformed = dict(stage.inputs)
    passes = {}
    for adapter in (targets, initiative, admission, effects):
        for unit in adapter.UNITS:
            passes.setdefault(unit, []).append(adapter.instrument)
    for unit, edits in passes.items():
        text = transformed[unit].decode()
        for edit in edits:
            text = edit(text, unit)
        transformed[unit] = text.encode()
    profiles.validate_elf(plain_path(elf).read_bytes(), PROFILE)
    return stage.publish(transformed, {
        'format': 'at1-resource-aot-output-v2',
        'instrumenter_sha256': sha(Path(__file__).read_bytes()),
        'adapter_sources': adapters,
        'input': {'elf_sha256': PROFILE['elf_sha256'], 'resource_profile_sha256': adapters[profiles.PROFILE_FILE]},
        'hooks': RESOURCE_HOOKS,
        'assets': {name: sha(transformed[name]) for name in (
            'at1_pack_members.hpp', 'at1_resource_binding.hpp', 'at1_display_bindings.hpp',
            'at1_field_coverage_bindings.hpp')},
        'allocator': {'pc': f"{LOADER['allocator_start']:08X}", 'unit': Path(LOADER['owner']).stem,
                      'entry': LOADER['allocator_entry'], 'continuation': f"{LOADER['continuation']:08X}"},
    })
