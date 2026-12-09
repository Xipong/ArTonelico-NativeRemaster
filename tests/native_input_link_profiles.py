"""Explicit test translation units, not source receipts or staged-file profiles.

The PC mouse fixture includes System and Coordinator implementation files itself.
Adding them here would compile duplicate definitions. Headers remain dependencies,
not translation units. SDL's optional host keymap stays in the runner's branch.
"""
PC_MOUSE_LINK_MODULES = (
    'at1_pointer', 'at1_pointer_runtime', 'at1_dialogue_pointer',
    'at1_crafting_pointer', 'at1_recipe_pointer', 'at1_items_pointer',
    'at1_items_categories', 'at1_items_confirmation', 'at1_items_target',
    'at1_shop_pointer', 'at1_battle_pointer', 'at1_input_prompts',
)

# Coordinator executables link the regular owners directly.
PC_DESKTOP_LINK_MODULES = (*PC_MOUSE_LINK_MODULES, 'at1_desktop_pointer', 'at1_system_menu', 'at1_widescreen')
