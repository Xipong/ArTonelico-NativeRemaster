"""Complete current package inputs, with invented PE/AOT boundaries.

The native code, profiles and transform tools are real. The generated unit and
receipts describe synthetic exporter data only; they do not certify retail AOT,
Windows linking, playback or gameplay. Production validators run unchanged.
"""
from pathlib import Path
import hashlib
import json
import sys


def runtime_identity(modified_sources=None):
    """Bind every file of the synthetic runtime, including unchanged sources."""
    modified = {name: hashlib.sha256(data).hexdigest()
                for name, data in (modified_sources or {}).items()}
    snapshot = {
        'format': 'at1-source-tree-v1',
        'base_revision': '1' * 40,
        'root_prefix': 'upstream/runtime',
        'files': {
            'CMakeLists.txt': hashlib.sha256(b'project(test-runtime)\n').hexdigest(),
            **modified,
        },
        'diff_sha256': hashlib.sha256(b'synthetic reviewed diff' if modified else b'').hexdigest(),
    }
    encoded = json.dumps(snapshot, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode('utf-8')
    return {
        'revision': snapshot['base_revision'],
        'root_prefix': snapshot['root_prefix'],
        'modified_files': modified,
        'source_files': snapshot['files'],
        'diff_sha256': snapshot['diff_sha256'],
        'binding_format': snapshot['format'],
        'manifest_sha256': hashlib.sha256(encoded).hexdigest(),
    }


def install(test, port, project, put, json_put):
    original_modules = sys.modules.copy()
    fixture_project = test.project.resolve()

    def restore_project_imports():
        for name, module in tuple(sys.modules.items()):
            path = getattr(module, '__file__', None)
            if not path or not Path(path).is_relative_to(fixture_project):
                continue
            if name in original_modules:
                sys.modules[name] = original_modules[name]
            else:
                del sys.modules[name]

    # The fixture's package helpers import their own source modules. Remove
    # those bindings before another test opens a real ELF and project profile.
    test.addCleanup(restore_project_imports)
    build = port.build_helper()
    runtime = project / 'upstream/runtime'
    mappings = {**build.native_profile_sources(), **build.POINTER_NATIVE_SOURCES,
                **build.DESKTOP_NATIVE_SOURCES, **build.RECIPE_DESKTOP_NATIVE_SOURCES}
    direct = (*build._NATIVE_SOURCES.DIRECT_NATIVE_SOURCES,
              *(p for p, path in mappings.items() if p == path))
    for public in direct:
        put(test.project, public, (project / public).read_bytes())
    for public, staged in mappings.items():
        data = (project / public).read_bytes()
        put(test.project, public, data)
        if public != staged:
            put(test.runtime, staged, data)
    # These are public source dependencies, never an imported game or binary.
    for source in (project / 'tools').glob('*.py'):
        put(test.project, 'tools/' + source.name, source.read_bytes())
    for name in build.TEXTURE_LABEL_TOOLS:
        if name.startswith('localization/'):
            put(test.project, name, (project / name).read_bytes())
    # The current SOURCE tool inventory includes the campaign compiler. Give
    # its real schema validator compact invented inputs, not the full campaign
    # catalogs copied into every exporter case. These rows certify no retail.
    search_path = sys.path[:]
    try:
        sys.path.insert(0, str(project / 'tools'))
        import compile_campaign_targets as campaign
    finally:
        sys.path[:] = search_path
    story_targets = dict(format=campaign.STORY_FORMAT, binding=campaign.story.BINDING,
        targets={'Event/0.evd:dialogue/0': dict(source_sha256='a' * 64, parts={'0': 'Fixture story'})})
    ui_targets = dict(format=campaign.UI_FORMAT, elf_sha256=campaign.story.BINDING['elf_sha256'],
        targets={'SLPS_256.04:ui/cstr/00000000': dict(source_sha256='b' * 64, parts=['Fixture UI'])})
    campaign.validate_authored_targets(story_targets, ui_targets)
    json_put(test.project, port.CAMPAIGN_TARGETS[0], story_targets)
    json_put(test.project, port.CAMPAIGN_TARGETS[1], ui_targets)
    put(test.project, 'localization/ru-campaign/README.md',
        'Invented authored-target rows for exporter fixtures; not retail-derived text.\n')
    for name in ('config/native-resource-profile.json', 'config/ui-layout.json', build.UI_PROFILE_SOURCE,
                 build.TEXTURE_LABEL_PROFILE, port.PC_SETTINGS_TEXT_SAMPLE,
                 port.PC_SETTINGS_TEXT_GUIDE, 'localization/README.md'):
        put(test.project, name, (project / name).read_bytes())
    resource_tools = build.resource_profile(test.project)
    resource_adapters = (name.removeprefix('upstream/runtime/') for name in resource_tools.RESOURCE_RUNTIME_ADAPTERS)
    for name in (*build.ADX_SOURCES, *build.FMV_PRODUCER_HEADERS, *port.COMPONENT_CONSUMERS, *resource_adapters,
                 'runtime/include/ps2/battle_pointer_setter.hpp',
                 'runtime/include/ps2/recipe_pointer_setter.hpp',
                 'runtime/include/ps2/items_target_setter.hpp',
                 *build._NATIVE_SOURCES.SCENE_CAMERA_HEADERS,
                 'host/main.cpp', 'host/music_capture_file.hpp'):
        if name != 'CMakeLists.txt':
            put(test.runtime, name, (runtime / name).read_bytes())
    put(test.runtime, 'runtime/src/kernel.cpp', '// invented setter boundary; not executed\n')
    put(test.runtime, 'runtime/src/system.cpp', '// invented source inventory boundary\n')
    put(test.runtime, 'CMakeLists.txt', '# complete synthetic native source inventory\n' +
        '\n'.join(sorted({n for n in (*(path for public, path in mappings.items() if public != path), *build.ADX_SOURCES)
                          if n.endswith('.cpp') or n == 'runtime/src/render/gpu/hwdraw.wgsl'}
                         | {"${AT1_NATIVE_SOURCE_DIR}/" + Path(public).name for public in direct if public.endswith(".cpp")})) + '\n')
    test.native_receipt['canonical_native_sources'] = {name: port.digest(test.project / name) for name in (*mappings, *direct)}
    test.native_receipt['entrypoint_source_files'] = {name: port.digest(test.project / name) for name in port.EMBEDDED_ENTRY_SOURCES}
    fonts = build.font_profile_tools()
    test.native_receipt['font_assets'] = fonts.admit(test.project)
    fonts.install(test.project, test.nb, test.native_receipt['font_assets'])
    test.native_receipt['payload'].update(test.native_receipt['font_assets'])
    test.native_receipt['entrypoint_source_files'].update({name: port.digest(test.project / name)
                                                         for name in (fonts.READER, fonts.TOOL)})
    test.native_receipt['build_driver'] = {'path': '/synthetic/build_windows.py', **port.binding(test.project / 'tools/build_windows.py')}
    test.native_receipt['native_hd'] = test.hd_stamp()
    generated = test.root / 'synthetic native generated'
    authored = build.authored_instrumenter()
    wave_units = authored.units_for(authored.PRODUCTION)
    authored_binding = 'authored_effect-hooks-binding.json'
    for name in sorted({'unit_0000.cpp', 'unit_0001.cpp', 'unit_0005.cpp', 'unit_0006.cpp'} | wave_units):
        put(generated, name, '// invented AOT; package integrity fixture only\n')
    test.native_receipt['generated'] = str(generated)
    canonical = test.native_receipt['canonical_native_sources']
    profile = build.ui_source_profile(test.project)
    ui_profile = json.loads((test.project / build.UI_PROFILE_SOURCE).read_text())
    label_sources = build.texture_label_source_files(test.project)
    resource = build.resource_manifest_binding(test.project)
    test.native_receipt['resource_manifest'] = resource
    for mode, filename in build.NATIVE_TRANSFORMS:
        script = test.project / ('tools/instrument_' + mode + '_units.py')
        inputs = {p.name: port.digest(p) for p in generated.iterdir()}
        record = {'format': 'synthetic-exporter-' + mode, 'fixture': True,
                  'instrumenter_sha256': port.digest(script),
                  'input': {'elf_sha256': port.RESOURCE_ELF_SHA, 'files': inputs}, 'files': dict(inputs)}
        hooks = {'script': {'path': '/synthetic/' + script.name, **port.binding(script)},
                 'raw_inputs': {'generated_files': {name: {'sha256': value} for name, value in inputs.items()
                                                    if Path(name).suffix in build.CPP_SUFFIXES}}}
        if mode == 'ui_text':
            by_group = lambda group: [f"{int(h['address'], 16):08X}" for h in ui_profile['hooks'] if h['group'] == group]
            modules = build.UI_INSTRUMENTATION_SOURCES
            module_sources = {name: canonical[name] for name in modules}
            record.update(format='at1-ui-unit-output-v1', source_profile=profile,
                          module_sources=module_sources,
                          hooks={pc: 'unit_0000.cpp' for pc in by_group('ui')},
                          prompt_hooks={pc: 'unit_0000.cpp' for pc in by_group('prompt')},
                          delegated_metrics=by_group('metric'), delegated_copies=by_group('copy'),
                          system_widgets={'unit': 'unit_0000.cpp', 'entry': '002CD860', 'fixture': True})
            record['input'].update(format='at1-ui-unit-input-v2', profile_id=profile['id'], profile_sha256=profile['sha256'])
            hooks.update(source_profile=profile,
                         staged_module_sources={staged: module_sources[name] for name, staged in modules.items()})
        elif mode == 'name_text':
            hooks['staged_module_sources'] = {port.runtime_native_path(n): canonical['native/' + n] for n in port.NAME_NATIVE_FILES}
        elif mode == 'battle_pointer':
            hooks['staged_module_sources'] = {port.runtime_native_path(n): canonical['native/' + n] for n in port.BATTLE_NATIVE_FILES}
            hooks['setter_sources'] = {n: port.binding(test.runtime / n) for n in
                                      ('runtime/src/kernel.cpp', 'runtime/include/ps2/battle_pointer_setter.hpp')}
        elif mode in ('resource', 'audio'):
            adapters = (resource_tools.adapter_sources(test.project, test.runtime) if mode == 'resource' else
                        {'native/' + n: canonical['native/' + n] for n in
                         ('at1_native_music.hpp', 'at1_native_music.cpp', 'at1_audio_contract.hpp',
                          'at1_audio_codec.hpp', 'at1_audio_trace.hpp',
                          'at1_audio_guest_read.inc', 'at1_audio_trace.inc',
                          'at1_audio_adx.inc', 'at1_mono_audio.hpp')})
            if mode == 'audio':
                adapters.update({'upstream/runtime/' + name: port.digest(test.runtime / name)
                                 for name in port._NATIVE_SOURCES.AUDIO_RUNTIME_ADAPTERS})
            pcs = (set(port.RESOURCE_CURRENT_HOOK_PCS).union(*port.RESOURCE_OPTIONAL_HOOK_PCS.values())
                   if mode == 'resource' else port.audio_hook_pcs())
            record.update(format=build.SLICE_FORMATS[mode], adapter_sources=adapters,
                          hooks={pc: 'unit_0000.cpp' for pc in pcs})
        elif mode == 'authored_effect':
            units = {}
            for name in sorted(wave_units):
                path = put(generated, name, '// invented authored wave transform\n')
                units[name] = {'before': inputs[name], 'after': port.digest(path)}
            record = {'format': authored.FORMAT, 'slice': authored.PRODUCTION,
                      'elf_sha256': port.RESOURCE_ELF_SHA, 'units': units}
            hooks['asset_instrumenter'] = port.binding(test.project / 'tools/instrument_effect_asset_units.py')
            hooks['glyph_instrumenter'] = port.binding(test.project / 'tools/instrument_glyph_cache_units.py')
            hooks['hse_screen_instrumenter'] = port.binding(test.project / 'tools/instrument_hse_screen_writers.py')
            hooks['hse_timeline_instrumenter'] = port.binding(test.project / 'tools/instrument_hse_timeline.py')
            hooks['hse_pose_instrumenter'] = port.binding(test.project / 'tools/instrument_hse_pose.py')
            hooks['binding'] = {'path': authored_binding, **port.binding(json_put(test.root, authored_binding, record))}
        elif mode == 'screen':
            import importlib.util
            spec = importlib.util.spec_from_file_location('_fixture_screen', project/'tools/instrument_screen_units.py')
            screen = importlib.util.module_from_spec(spec)
            search = sys.path[:]
            try:
                sys.path.insert(0,str(project/'tools'));spec.loader.exec_module(screen)
            finally:
                sys.path[:] = search
            for name in screen.MODULES:
                data = (project/name).read_bytes()
                put(test.project,name,data)
                if name.startswith('upstream/runtime/'):
                    put(test.runtime,name.removeprefix('upstream/runtime/'),data)
            record.update(format='at1-screen-unit-output-v1',module_sources=screen.module_sources(test.project))
        elif mode == 'texture_label':
            modules = {**build.TEXTURE_LABEL_NATIVE_SOURCES,
                       'native/at1_native_ui.hpp': 'native/at1_native_ui.hpp'}
            record.update(format='at1-texture-label-unit-output-v3',
                          profile_sha256=label_sources[build.TEXTURE_LABEL_PROFILE]['sha256'],
                          module_sources={n: canonical[n] for n in modules},
                          source_bindings={'caption_draw': 'unit_0005.cpp', 'startup': 'unit_0006.cpp'})
            record['input']['profile_sha256'] = record['profile_sha256']
            hooks.update(source_files=label_sources, staged_module_sources={mirror: canonical[n] for n, mirror in modules.items()})
        receipt = json_put(generated, filename, record)
        hooks['receipt'] = {'path': str(receipt), **port.binding(receipt)}
        test.native_receipt[mode + '_hooks'] = hooks
    # Sidecars follow the complete producer chain, never a successor's input.
    (generated / authored_binding).write_bytes((test.root / authored_binding).read_bytes())
    test.native_receipt['ui_source_profile'] = build.validate_ui_profile_receipt(generated, test.native_receipt, test.project)
    test.native_receipt['native_slices'] = build.validate_slice_receipts(generated, test.runtime, test.native_receipt, test.project)
    test.rebind_runtime_receipt()
    test.complete_native_profile = True


def bind_invented_elf(test, port, elf_sha256, json_put):
    """Bind synthetic component bytes without bypassing producer validators.

    Component import/export tests substitute one exact tiny ELF identity at the
    test seam. Every generated-stage digest and texture profile follows that
    identity. This does not qualify retail hooks, compiled code or gameplay.
    """
    build = port.build_helper()
    generated = Path(test.native_receipt['generated'])
    test.native_receipt['elf_sha256'] = elf_sha256
    profile = json.loads((test.project / build.TEXTURE_LABEL_PROFILE).read_text())
    profile['elf_sha256'] = elf_sha256
    json_put(test.project, build.TEXTURE_LABEL_PROFILE, profile)
    sources = build.texture_label_source_files(test.project)
    test.native_receipt['texture_label_hooks']['source_files'] = sources
    inputs = {p.name: port.digest(p) for p in generated.iterdir() if p.suffix in build.CPP_SUFFIXES}
    authored = build.authored_instrumenter()
    original = json.loads((generated / authored.RESULT).read_text())
    inputs.update({name: change['before'] for name, change in original['units'].items()})
    for mode, filename in build.NATIVE_TRANSFORMS:
        path = generated / filename
        record = json.loads(path.read_text())
        if mode == 'authored_effect':
            record['elf_sha256'] = elf_sha256
        else:
            record['input'].update(elf_sha256=elf_sha256, files=dict(inputs))
            record['files'] = dict(inputs)
        if mode == 'resource':
            record['adapter_sources'] = build.resource_profile(test.project).adapter_sources(test.project, test.runtime)
        if mode == 'texture_label':
            record['profile_sha256'] = sources[build.TEXTURE_LABEL_PROFILE]['sha256']
            record['input']['profile_sha256'] = record['profile_sha256']
        json_put(generated, filename, record)
        hooks = test.native_receipt[mode + '_hooks']
        hooks['receipt'] = {'path': str(path), **port.binding(path)}
        hooks['raw_inputs'] = {'generated_files': {name: {'sha256': value} for name, value in inputs.items()
                                                 if Path(name).suffix in build.CPP_SUFFIXES}}
        if mode == 'authored_effect':
            label = mode + '-hooks-binding.json'
            hooks['binding'] = {'path': label, **port.binding(json_put(generated, label, record))}
            inputs = build.authored_transition_units(inputs, record['units'])
        inputs[filename] = port.digest(path)
    test.native_receipt['ui_source_profile'] = build.validate_ui_profile_receipt(generated, test.native_receipt, test.project)
    test.native_receipt['native_slices'] = build.validate_slice_receipts(generated, test.runtime, test.native_receipt, test.project)
    test.rebind_runtime_receipt()
