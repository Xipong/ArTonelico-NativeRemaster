"""Ordered source inventories, not runtime ownership or input policy.

These are current receipt profiles. They are deliberately not one union of all
input code, nor a CMake/test translation-unit list. Callers keep their own hashes,
source guards, mode selection and staged-file validation.
"""
from types import MappingProxyType

CHOICE_SOURCES = ('native/at1_ui_coordinates.hpp', 'native/at1_pointer.hpp', 'native/at1_pointer.cpp',
               'native/at1_pointer_runtime.hpp', 'native/at1_pointer_runtime.cpp')
DESKTOP_COORDINATOR_SOURCES = tuple('native/input/desktop/' + name for name in (
    'coordinator.hpp', 'action_helpers.hpp', 'media.hpp',
    'actions.cpp', 'battle.cpp', 'extras.cpp', 'field.cpp', 'inventory.cpp', 'lifecycle.cpp', 'menus.cpp', 'presentation.cpp'))
DESKTOP_ADAPTER_SOURCES = tuple('native/'+name+ext for name in
    ('at1_crafting_pointer', 'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer',
     'at1_items_pointer', 'at1_items_categories', 'at1_items_confirmation', 'at1_items_target')
    for ext in ('.hpp', '.cpp')) + DESKTOP_COORDINATOR_SOURCES
DESKTOP_SUPPORT_HEADERS = (
    'native/at1_presentation_exchange.hpp', 'native/at1_presented_history.hpp', 'native/at1_presented_geometry.hpp',
    'native/at1_source_ui.hpp', 'native/at1_ui_owner.hpp', 'native/at1_source_menu_registry.hpp', 'native/at1_menu_keyboard_sites.inc',
    'native/at1_source_title_session.hpp', 'native/at1_title_source.hpp',
    'native/at1_interaction_environment.hpp', 'native/at1_draw_evidence_buffer.hpp',
    'native/at1_source_ram_view.hpp', 'native/at1_guest_source_ram.hpp', 'native/at1_source_item_list.hpp', 'native/at1_inventory_pointer.hpp', 'native/at1_list_pointer.hpp', 'native/at1_list_records.hpp', 'native/at1_extra_source.hpp',
    'native/at1_source_media.hpp', 'native/at1_field_pointer.hpp',
    'native/at1_field_grid.hpp', 'native/at1_field_collision.hpp', 'native/at1_field_floor_picker.hpp')
# Coordinator owns Shop bridges even when Recipe source hooks are disabled.
# Keep this transitive C++ dependency in the desktop and menu receipt closure.
SHOP_SOURCES = ('native/at1_shop_pointer.hpp', 'native/at1_shop_pointer.cpp')
DESKTOP_SOURCES = CHOICE_SOURCES + DESKTOP_ADAPTER_SOURCES + DESKTOP_SUPPORT_HEADERS + SHOP_SOURCES
# Preserve the builder's existing insertion order as well as the source sets.
DESKTOP_STAGED_ORDER = CHOICE_SOURCES + DESKTOP_SUPPORT_HEADERS[:2] + DESKTOP_ADAPTER_SOURCES + DESKTOP_SUPPORT_HEADERS[2:] + SHOP_SOURCES
RECIPE_MODULE = ('at1_recipe_pointer.hpp', 'at1_recipe_pointer.cpp',
                 'at1_source_item_list.hpp', 'at1_inventory_pointer.hpp', 'at1_list_pointer.hpp', 'at1_source_ram_view.hpp', 'at1_list_records.hpp')
BATTLE_MODULE = ('at1_battle_pointer.hpp', 'at1_battle_pointer.cpp')
RECIPE_DESKTOP_SOURCES = DESKTOP_SOURCES
SOURCE_PROFILES = MappingProxyType({
    'desktop': DESKTOP_SOURCES,
    'recipe_desktop': RECIPE_DESKTOP_SOURCES,
    'recipe_module': tuple('native/'+name for name in RECIPE_MODULE),
    'battle_module': tuple('native/'+name for name in BATTLE_MODULE),
})


def staged_sources(profile: str) -> dict[str, str]:
    """A fresh ordered map. No filesystem reads or optional-profile admission."""
    sources = SOURCE_PROFILES[profile]
    if profile == 'desktop':
        sources = DESKTOP_STAGED_ORDER
    elif profile == 'recipe_desktop':
        sources = DESKTOP_STAGED_ORDER + RECIPE_DESKTOP_SOURCES[len(DESKTOP_SOURCES):]
    return {name: name for name in sources}
