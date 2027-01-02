#pragma once
#include "at1_text_overlay.hpp"
#include "at1_input_prompts.hpp"
#include "at1_ui_coordinates.hpp"
#include <vector>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace at1::native_ui { struct Canvas; }
namespace ps2::at1_ui_text {
bool checkpoint_identity(std::array<std::uint8_t,32> &digest);
void restore_checkpoint();
void retire_replaced_heap();

// AT1UI01 cold admission. Charge the three static vector reservations
// independently of variable payloads and the shared guest allocation.
inline constexpr std::size_t static_index_budget=8u<<20;
inline constexpr std::size_t static_row_charge=256;
inline constexpr auto package_max_rows=static_index_budget/static_row_charge;
inline constexpr unsigned package_max_row_bytes=4096;
inline constexpr std::size_t package_max_bytes=32u<<20;

// Initialize the label face on the EE owner before entering the game loop.
// Admitted native label owners require this face; renderer failure is fatal.
void prepare_label_font();
// Cold bootstrap supplies the same selected face used by the text adapter.
void set_dialogue_font(const at1_text::NativeFontConfig &font);
// The producer authenticates the speaker, translated row, authored box and
// fade. This uses the same outline face and sample lattice as menu text.
bool label_font_ready();
// Borrow for synchronous submission only: storage is scratch or the EE label
// cache, and may be invalidated by another preparation or a font reset.
// The measurement pass uses authored_em before choosing a frame width.
// The draw can fit a long caption within the resulting box.
enum class SpeakerFit { authored_em, fit_width };
const ::at1::native_ui::Canvas *prepare_speaker_name(unsigned id, std::u32string_view translated,
    int x16, int y16, std::uint32_t rgb, unsigned opacity, ::at1::native_ui::Canvas &scratch,
    bool *width_exceeded=nullptr,int extend_left=0,int extend_right=0,
    ::at1::ui_coordinates::Edge dock=::at1::ui_coordinates::Edge::center,
    SpeakerFit fit=SpeakerFit::authored_em);

// Exact plain C-strings and CP932 character identities recovered from the ELF.
struct MenuLabel { std::uint32_t source; std::array<std::uint16_t, 8> pairs; };
struct MenuCodepoint { std::uint16_t pair; char32_t scalar; };
struct SystemLabels {
    std::span<const MenuLabel> labels;
    std::span<const MenuCodepoint> pairs;
};
inline constinit SystemLabels system_labels{}; // immutable AOT character identities
struct LabelText {
    std::array<char32_t,21> decoded{}, edited{};
    std::uint8_t value_size{}, edit_size{};
    std::u32string_view value() const {return {decoded.data(),value_size};}
    std::u32string_view edit() const {return {edited.data(),edit_size};}
};
// A native System page owns the selected decoded text, including an optional
// user edit. Its renderer uses the same face, fitting and fallback as type 16.
std::optional<LabelText> system_value(std::uint32_t source);
const ::at1::native_ui::Canvas *prepare_setting_value(const LabelText &,int x16,int y16,
    unsigned opacity,::at1::native_ui::Canvas &scratch);
// Zero leaves a foreign source owner. Two completes the owned native Canvas
// or intentional hide, returning to the type-15/16 caller. No extra flush.
int draw_menu_label(Cpu &, std::span<const MenuLabel> main, std::span<const MenuLabel> system,
                    std::span<const MenuLabel> items_names, std::span<const MenuCodepoint> pairs);
// Configure once AFTER story/core configure and BEFORE cold boot. Present mode
// registers the immutable UI blob with at1_text_heap.hpp's shared pool. Empty
// path disables this module; it never allocates a second guest heap block.
// The existing at1_text provider owns all tiles/cache fills; UI only obtains
// advances through its public rasterizer. Japanese/unknown pairs stay native.
bool configure(const std::filesystem::path &package, const at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error);
inline bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    return configure(package, at1_text::ColdTextElf(elf), mode, font, error);
}
// Diagnostics/controlled observers may inspect the padded payload or explicitly
// publish a copied legal shared-heap subspan. Production observe() ensures and
// publishes it automatically through at1_text_heap.hpp at a bound entry seam.
std::span<const std::uint8_t> guest_blob();
std::span<const char32_t> required_glyphs();
// Cold name intake borrows the already validated UI rows, never reopens a
// mutable pathname or scans the wire table again. A row is keyed by its
// authenticated guest address, not string contents.
bool cold_name_source(const std::filesystem::path &package, at1_text::Mode mode,
                      const at1_text::NativeFontConfig &font);
struct ColdNameRow {
    std::span<const std::uint8_t> original, target;
    unsigned format{};
};
std::optional<ColdNameRow> cold_name_row(std::uint32_t source);
bool publish(std::uint32_t guest_base, std::string &error);
// Original-font help is independent of the translated story heap. Select by
// crystal number only; neither guest addresses nor control bytes come from disk.
struct CrystalHelp {
    unsigned index;
    std::vector<std::uint8_t> replacement;
};
std::vector<CrystalHelp> load_crystal_help(const std::filesystem::path &,const RetailElf &);
void present_crystal_help(std::span<const CrystalHelp>,std::span<const std::uint8_t> installed_elf,bool present);
bool state_requires_cold_boot();
// Read-only trigger for the parent's early shared-heap allocation. Only the two
// entry seams are considered; no write/implicit allocation is performed here.
bool wants_buffer(const Cpu &, std::uint32_t pc);
// The source-bound Help producer can measure a cold immutable direct target
// before the original widget constructs/scopes its guest drawing object.
std::span<const std::uint8_t> direct_layout_target(std::uint32_t source);
// The authenticated illustrated Help constructor skips stock metric retries
// when the draw can take a cold measured plan. It never installs its style.
bool has_illustrated_help_plan(std::uint32_t source);
bool help_measure_admitted(std::uint32_t object);
// Invoke at pinned AOT labels; false ALWAYS falls through. UI never handles a
// glyph leaf itself, so this implementation always returns false. Fatal drift of
// published/scoped buffers throws and must terminate the session.
bool observe(Cpu &, std::uint32_t pc);
// Native plan callees at the core text instructions (tools/native_plan.py).
// Both always return false; the source instruction and the core owner continue.
bool metric(Cpu &, std::uint32_t pc); // 1321d4/132cd8, before at1_text::metric_advance
bool copied_dialogue(Cpu &);          // 13f2e8, between the core slot retirement and publication
// EVD group width reduction immediately after the retail label strlen.
void size_choice_caption(Cpu &);
// Authenticated 2b9850 continuation before the retail plate/label anchor setup.
void size_attack_caption(Cpu &);
struct Counters {
    std::uint64_t matched{}, measurements{}, draws{}, metric_advances{},
                  refusals{}, deferred_templates{}, external_bindings{};
};
// Resolve only the active authenticated UI scope, otherwise the original pointer.
// Called at entry AFTER observe(), before the native prologue.
at1_input_prompts::SourceIdentity prompt_source_identity(const Cpu &, std::uint32_t pc);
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
