"""Production sources linked by the Items desktop coordinator/kernel fixtures."""
from pathlib import Path

_NATIVE = Path(__file__).resolve().parents[1] / "native"
ITEMS_KERNEL_SOURCES = tuple(_NATIVE / name for name in (
    "at1_pointer.cpp",
    "at1_pointer_runtime.cpp",
    "at1_crafting_pointer.cpp",
    "at1_dialogue_pointer.cpp",
    "at1_recipe_pointer.cpp",
    "at1_items_pointer.cpp",
    "at1_items_categories.cpp",
    "at1_items_confirmation.cpp",
    "at1_items_target.cpp",
    "at1_shop_pointer.cpp",
    "at1_battle_pointer.cpp",
    "at1_input_prompts.cpp",
    "at1_desktop_pointer.cpp",
    "at1_system_menu.cpp",
    "at1_widescreen.cpp",
))
