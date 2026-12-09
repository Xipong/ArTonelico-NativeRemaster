"""Explicit test translation units, separate from source receipt inventories.

PC mouse fixtures include the System owner for its private producer state.
The desktop Coordinator always links as real subsystem translation units.
"""
DESKTOP_COORDINATOR_LINK_MODULES = (
    'at1_desktop_pointer',
    'input/desktop/actions',
    'input/desktop/battle',
    'input/desktop/extras',
    'input/desktop/field',
    'input/desktop/inventory',
    'input/desktop/lifecycle',
    'input/desktop/menus',
    'input/desktop/presentation',
)

PC_MOUSE_LINK_MODULES = (
    'at1_pointer', 'at1_pointer_runtime', 'at1_dialogue_pointer',
    'at1_crafting_pointer', 'at1_recipe_pointer', 'at1_items_pointer',
    'at1_items_categories', 'at1_items_confirmation', 'at1_items_target',
    'at1_shop_pointer', 'at1_battle_pointer', 'at1_input_prompts',
    *DESKTOP_COORDINATOR_LINK_MODULES,
    'at1_widescreen',
)

# Coordinator executables link the regular owners directly.
PC_DESKTOP_LINK_MODULES = (*PC_MOUSE_LINK_MODULES, 'at1_system_menu')
