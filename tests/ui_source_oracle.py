"""Bounded UI CPU fixtures and byte preservation against admitted retail source."""
import re


def write_ui_text_fixture(output, *, raw, elf, dialogue=False):
    """Keep the UI CPU fixture's selected owners and controlled input boundary."""
    from aot_stage import publish
    from native_compilation_fixture import compilation, transform_stage
    import instrument_ui_text_units as ui
    source=compilation('text',raw=raw,elf=elf)
    files,metadata=transform_stage(ui,source.files,elf,original=source.original)
    if dialogue:
        import instrument_dialogue_pointer_units as pointer
        files,_=transform_stage(pointer,files,elf,original=source.original)
    publish(output,files)
    return metadata


def assert_native_list_preserves_source(original, observed, ui, *, help_layout):
    additions = [ui.BATTLE_NUMBER_INCLUDE, ui.native_list_insertion()]
    if help_layout:
        additions += [ui.HELP_INCLUDE, ui.HELP_MEASURE]
    for addition in additions:
        assert observed.count(addition) == 1
        observed = observed.replace(addition, '', 1)
    assert observed == original


def assert_wide_screen_preserves_source(name, original, observed, wide):
    assert name in ('unit_0003.cpp', 'unit_0005.cpp', 'unit_0006.cpp')
    observed = observed.removeprefix(wide.INCLUDE)
    if name != 'unit_0006.cpp':
        observed = observed.removeprefix(wide.BATTLE_HUD_INCLUDE)
    observed = re.sub(r'^    \(void\)ps2::at1_widescreen::session\(\)\.[^\n]*\n',
                      '', observed, flags=re.M)
    if name == 'unit_0005.cpp':
        assert observed.count(wide.GAUGE_TINT_CALL) == 1
        assert observed.count(wide.CAMP_TIMER_LAYOUT) == 1
        observed = observed.replace(wide.GAUGE_TINT_CALL, '', 1)
        observed = observed.replace(wide.CAMP_TIMER_LAYOUT, wide.CAMP_TIMER_ORIGIN, 1)
    if name == 'unit_0006.cpp':
        assert observed.count(wide.GAUGE_TYPE0_CALL) == 1
        assert observed.count(wide.GAUGE_TYPE0_TARGET) == 1
        observed = observed.replace(wide.GAUGE_TYPE0_CALL, '', 1)
        observed = observed.replace(wide.GAUGE_TYPE0_TARGET, '', 1)
    assert observed == original
