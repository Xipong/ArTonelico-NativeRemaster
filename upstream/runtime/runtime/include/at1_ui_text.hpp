#pragma once
#include "at1_text_overlay.hpp"
#include <vector>
#include <array>

namespace ps2::at1_ui_text {

// Initialize the label face on the EE owner before entering the game loop.
// A missing bundled face leaves the existing native label refusal in place.
void prepare_label_font();

// Exact plain C-strings and CP932 character identities recovered from the ELF.
struct MenuLabel { std::uint32_t source; std::array<std::uint16_t, 8> pairs; };
struct MenuCodepoint { std::uint16_t pair; char32_t scalar; };
// 0: foreign draw; 1: flush with this PC as RA; 2: resume the original
// type-15/16 caller without drawing a guest glyph.
int draw_menu_label(Cpu &, std::span<const MenuLabel> main, std::span<const MenuLabel> system,
                    std::span<const MenuLabel> items_names, std::span<const MenuCodepoint> pairs);
// Configure once AFTER story/core configure and BEFORE cold boot. Present mode
// registers the immutable UI blob with at1_text_heap.hpp's shared pool. Empty
// path disables this module; it never allocates a second guest heap block.
// The existing at1_text provider owns all tiles/cache fills; UI only obtains
// advances through its public rasterizer. Japanese/unknown pairs stay native.
bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error);
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error);
// Diagnostics/controlled observers may inspect the padded payload or explicitly
// publish a copied legal shared-heap subspan. Production observe() ensures and
// publishes it automatically through at1_text_heap.hpp at a bound entry seam.
std::span<const std::uint8_t> guest_blob();
std::span<const char32_t> required_glyphs();
bool publish(std::uint32_t guest_base, std::string &error);
bool state_requires_cold_boot();
// Read-only trigger for the parent's early shared-heap allocation. Only the two
// entry seams are considered; no write/implicit allocation is performed here.
bool wants_buffer(const Cpu &, std::uint32_t pc);
// Invoke at pinned AOT labels; false ALWAYS falls through. UI never handles a
// glyph leaf itself, so this implementation always returns false. Fatal drift of
// published/scoped buffers throws and must terminate the session.
bool observe(Cpu &, std::uint32_t pc);
struct Counters {
    std::uint64_t matched{}, measurements{}, draws{}, metric_advances{},
                  refusals{}, deferred_templates{}, external_bindings{};
};
// Resolve only the active authenticated UI scope, otherwise the original pointer.
// Called at entry AFTER observe(), before the native prologue.
std::uint32_t prompt_source_identity(const Cpu &, std::uint32_t pc);
Counters counters();
void report();
// Optional source-owner bridge for EVD choices. The caller authenticates the
// generation and owns BOTH buffers for the binding lifetime. Only register after
// actual original/translated bytes are in RAM; no inferred content identity.
// Revoke BEFORE source reuse. Revoking an active scope is fatal.
bool bind_external(std::uint64_t generation, std::uint32_t source,
                   std::span<const std::uint8_t> original, std::uint32_t translated,
                   std::span<const std::uint8_t> target, std::string &error);
void unbind_external(std::uint64_t generation);
}
