#pragma once
// UI identity only: no guest addresses, memory access, renderer or transport.
// Keep the existing qualified enum identity and implicit underlying type for ABI.
namespace ps2::at1_desktop_pointer {
enum class Owner { none, main_menu, choice, dialogue, items, recipe, battle, pc_page, equipment, status, save_slots, shop, cards, items_confirmation, formation, song_magic, items_target, help, install, title, title_extra, music_hall, movie_theater, gallery, grathnode, reyvateil, field };
}
