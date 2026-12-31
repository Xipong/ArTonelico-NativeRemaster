#pragma once

// Private source catalogue, guest layout and scope ownership shared by the UI
// text consumers. All mutable instances are defined together in state.cpp.
#include "../../at1_ui_text.hpp"
#include "../../at1_database.hpp"
#include "../../at1_guest_source_ram.hpp"
#include "../../at1_text_flow.hpp"

#include <array>
#include <bitset>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ps2::at1_ui_text::detail {
namespace db=::at1::database;
inline db::retail::Live live_database() { return {guest_source_ram()}; }
constexpr unsigned retail_rgb(unsigned intensity) { return std::min(255u,(intensity*255u+64u)/128u); }
using Bytes = std::vector<std::uint8_t>;
using IndexedRow = std::pair<std::uint32_t,std::size_t>;
struct Target {
    std::uint32_t source{},pointer{},blob_offset{};Bytes original,target;
    std::vector<std::uint32_t> ordinary;std::vector<std::string> controls;
    std::uint64_t generation{};unsigned format{};bool external{},live=true,seen{},copy_refusal_logged{};
    unsigned help_page=~0u;
    bool help_source{},skill_description{},flow_refusal_logged{};
    std::uint8_t recipe_speaker=0xff; // cold identity, checked against the live speaker at both seams
    std::vector<std::uint32_t> join_offsets; // normalized spaces, sorted by input position
    mutable ram_revision::Proof target_proof{};
};
struct HelpPage {
    ::at1::text_flow::Layout layout;
    std::uint32_t blob_offset{},pointer{};
    unsigned cell{},gap{};bool illustrated{};
    mutable ram_revision::Proof layout_proof{};
};
namespace flow=::at1::text_flow;
constexpr unsigned flow_slots=8,flow_stride=4096;
struct FlowScope {
    std::shared_ptr<const flow::Fit> fit;
    unsigned slot{},d{},h{},gap{},columns{},y{},top{};
    mutable ram_revision::Proof layout_proof{};
};
struct Scope {
    std::uint32_t sp,object,original,pointer,frame;
    std::size_t target;
    std::uint64_t copy_generation{};
    bool composed_heading{};
    std::uint32_t caption_anchor{};
    std::uint16_t caption_cell{};
    std::uint16_t caption_height{};
    unsigned help_page=~0u;
    std::uint8_t help_columns{};
    std::uint16_t help_cell{},help_gap{};
    std::array<std::uint8_t,126> help_layout{};
    std::optional<FlowScope> flow{};
};
// These are native dialogue slots, not a second guest allocation or aliases for
// their mutable +244 copies. Only the exact producer below may publish a layout.
constexpr std::uint32_t copy_base=0xc3fb98,copy_stride=480,copy_count=5;
struct CopyBinding {
    std::uint64_t generation{};std::uint32_t pointer{},id{},selector{};
    std::size_t target{};Bytes layout;
    mutable ram_revision::Proof layout_proof{};
};
struct RecipeMessage {
    std::uint32_t owner{},sp{},source{},retire{},producer{};
    std::size_t format{},name{};
    Bytes jp,ru;
};
struct SalonPrice {
    const Cpu *cpu{};
    unsigned owner{},sp{},kind{},amount{};
    std::size_t row{};
    Bytes jp,ru;
    bool enqueued{};
};
void salon_price_observe(const Cpu &,unsigned);
std::size_t take_salon_price(const Cpu &,unsigned,Bytes &,Bytes &);
// Inventory grant notices compose any selected item through the common
// stock formatter. Its JP bytes stay canonical until the copied layout.
struct ItemReceipt {
    const Cpu *cpu{};
    unsigned sp{},owner{},name{};
    std::size_t format{};
    Bytes jp,ru;
    bool enqueued{};
};
void receipt_observe(const Cpu &,unsigned);
std::size_t take_receipt_copy(const Cpu &,unsigned,Bytes &,Bytes &);
struct PickupMessage {
    const Cpu *cpu{};
    unsigned sp{},show{},full_show{},dest{},item{},quantity{},name{},format{},speaker{};
    Bytes badge,jp,ru;
    bool ready{},popup{};
};
struct State {
    at1_text::Mode mode=at1_text::Mode::observe_only;bool attempted{},configured{},proportional{};
    std::uint32_t base{},pool_offset{};Bytes blob,font;std::vector<Target> targets;
    std::array<std::uint8_t,32> package_digest{};
    std::filesystem::path admitted_package;
    at1_text::NativeFontConfig admitted_font;
    std::bitset<65536> original_glyphs;
    // The AT1UI01 prefix is immutable and keeps its wire order/row indices.
    // External generations reuse slots only in the independent suffix.
    std::vector<IndexedRow> static_sources,static_blob_offsets;
    // Sources and translations share guest RAM. Index both disjoint spans
    // by start, and own each row by generation (zero means a reusable slot).
    std::map<std::uint32_t,std::size_t> external_ranges;
    std::multimap<std::uint64_t,std::size_t> external_slots;
    std::vector<char32_t> glyphs;
    std::vector<std::pair<std::uint16_t,at1_text::NativeGlyphMetrics>> metrics;
    std::vector<HelpPage> help_pages;
    unsigned flow_offset{};
    std::map<std::array<unsigned,7>,std::shared_ptr<const flow::Fit>> flow_cache;
    std::map<std::array<unsigned,5>,unsigned> skill_flow_profiles;
    std::vector<Scope> scopes;
    std::array<CopyBinding,copy_count> copies{};std::uint64_t copy_generation{};
    RecipeMessage recipe,heading,crafting_heading;
    SalonPrice salon_price{};
    PickupMessage pickup;
    ItemReceipt receipt;
    bool heading_ready{};
    Target composed_draw;
    Bytes composed_saved;
    ram_revision::Proof font_proof{};
};
extern State state;
extern Counters stats;

inline constexpr unsigned recipe_slots(std::uint32_t source) {
    switch(source) {
    case 0xa5fa50:case 0xa5fa78:case 0xa5fbd8:
    case 0xa5fee8:case 0xa5fef8:case 0xa5ff18:return 1;
    case 0xa5faf8:return 3;
    case 0xa5fb38:case 0xa5fb88:return 4;
    default:return 0;
    }
}
struct RecipeEdge { std::uint32_t pc,delay,retire;unsigned owner_register,slots; };
struct CraftingHeadingEdge {
    unsigned format,call,draw_return,widget,source_offset;
};
inline constexpr CraftingHeadingEdge crafting_headings[]={
    {0xa5fee8,0x31ebb0,0x31ecf8,0x4275f0,86},
    {0xa5fef8,0x31f474,0x31f6fc,0x426d50,1100},
    {0xa5ff18,0x31fdd0,0x31fdf4,0x427f20,436},
};
inline constexpr unsigned pickup_money=0xa0b260, pickup_topic=0xa105d8,
    pickup_delivery=0xa3c700;
inline constexpr std::array<unsigned,4> procurement_formats{0xa3c538,0xa3c590,0xa3c5e0,0xa3c630};
inline constexpr unsigned first_skill=0xa40860,next_skill=0xa40870,learned_skills=0xa40880;
inline constexpr auto pickup_full=0xa0b278u,pickup_plural=0xa0b2b0u,pickup_single=0xa0b2d0u;
inline constexpr unsigned skill_card_rows=4;
inline constexpr unsigned items_card_rows=4;
struct AttackCaptionLayout {unsigned plate_width, cell, ink_width;};

void require(bool ok, const char *message);
bool span(std::uint32_t p, std::size_t n);
bool equal(std::uint32_t p, std::span<const std::uint8_t> b);
bool equal_owned(ram_revision::Proof &proof,std::uint32_t p,std::span<const std::uint8_t> b);
bool equal_token(std::uint32_t start,std::uint32_t current,std::span<const std::uint8_t> b);
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t p);
Bytes read(const std::filesystem::path &p, std::size_t limit);
bool original_pair(std::uint16_t p);
void index_original_font();
void parse(Target &t, bool translated, at1_text::ChoiceLiteral literal={});
void parse_authenticated_elf_source(Target &t, std::span<const std::uint8_t> source);
std::uint32_t address(std::uint32_t offset, std::uint32_t n);
std::uint32_t object(const Cpu &c,std::uint32_t pc);
std::size_t indexed_row(const std::vector<IndexedRow> &index,std::uint32_t key);
std::size_t find_source(std::uint32_t p);
bool admission(const Target &t,std::uint32_t o);
bool binding();
CopyBinding *find_copy(std::uint32_t o);
bool copy_frame(const Cpu &c);
const RecipeEdge *recipe_edge(std::uint32_t pc);
void capture_recipe_message(const Cpu &c,const RecipeEdge &e);
void commit_recipe_heading(const Cpu &c,std::uint32_t pc);
bool begin_recipe_heading(const Cpu &c,std::uint32_t o);
unsigned item_detail_owner(const Cpu &c);
bool begin_item_category(const Cpu &c,unsigned object);
void capture_crafting_heading(const Cpu &c,const CraftingHeadingEdge &e);
bool begin_crafting_heading(const Cpu &c,std::uint32_t o);
std::size_t take_recipe_copy(const Cpu &c,std::uint32_t source,Bytes &jp,Bytes &ru);
std::size_t take_procurement_copy(const Cpu &,unsigned,Bytes &,Bytes &);
std::size_t take_learned_skills(const Cpu &,unsigned,Bytes &,Bytes &);
void pickup_observe(const Cpu &c,unsigned pc);
std::size_t take_pickup_copy(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru);
void copied_dialogue(Cpu &c);
decltype(state.metrics)::iterator glyph_metric(std::uint16_t pair);
std::optional<std::vector<flow::Token>> plain_tokens(const Target &t,unsigned cell,
                                                    bool reserve_cell=false,flow::Wrap wrap=flow::Wrap::greedy);
flow::Error plain_plan(const Target &t,unsigned cell,unsigned width,flow::Layout &out,
                       bool reserve_cell=false,flow::Wrap wrap=flow::Wrap::greedy,unsigned rows=20);
void prepare_help_pages(std::span<const std::uint8_t> elf);
bool skill_panel(const Target &t,unsigned object);
bool skill_card_draw(const Cpu &c,unsigned object);
bool items_card_draw(const Cpu &c,unsigned object);
std::optional<flow::Box> detail_card_box(const Cpu &c,const Target &t,unsigned object);
struct ProfileCell { unsigned x,width,rows; };
ProfileCell profile_cell(const Cpu &c,const Target &t,unsigned object);
std::optional<flow::Box> direct_flow_box(const Target &t,unsigned o,unsigned fixed_rows=0);
bool prepare_flow_scope(const Target &t,const flow::Box &box,Scope &scope,unsigned fixed_rows=0,bool detail_card=false);
void begin_flow_scope(const Scope &scope);
bool begin_song_description(const Cpu &,unsigned);
bool begin_reward_heading(const Cpu &c,std::uint32_t o);
bool begin_song_description(const Cpu &c,std::uint32_t o);
// Text rows use guest sixteenths. Keep the cap line independent of width.
inline constexpr unsigned caption_height=16*16;
unsigned caption_width(const Target &t,unsigned cell,bool require_metrics);
void center_caption_height(Scope &s,unsigned height);
AttackCaptionLayout attack_caption_layout(const Target &t);
bool attack_caption_pass(const Cpu &c,std::uint32_t o);
bool fit_attack_caption(const Cpu &c,const Target &t,Scope &s);
bool fit_collection_field(const Cpu &c,const Target &t,Scope &s);
bool fit_centered_widget(const Cpu &c,const Target &t,std::span<const std::uint8_t> original,Scope &s);
void metric(Cpu &c,std::uint32_t pc);
void end(Cpu &c,std::uint32_t pc);
bool ensure_published(Cpu &c,std::uint32_t pc);
unsigned selected_save_width(unsigned widget);
void save_slot_text(Cpu &c);
void save_slot_glyph(Cpu &c);

} // namespace ps2::at1_ui_text::detail
