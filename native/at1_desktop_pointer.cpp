#include "at1_desktop_pointer.hpp"
#include "at1_widescreen.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/items_target_setter.hpp"
#include "ps2/battle_pointer_setter.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <limits>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>


namespace ps2::at1_desktop_pointer {
namespace {

struct NativeMenuStage { std::uint32_t initialize, update; };
struct NativeMenuSpec {
    Owner owner;
    unsigned object_bytes;
    std::array<std::uint32_t,4> callbacks; // initialize, destroy, tick, draw
    std::span<const NativeMenuStage> stages;
};
constexpr NativeMenuStage equipment_stages[] = {
    {0x30dde8,0x30e0b4}, {0x30e284,0x30e668}, {0x30e9b8,0x30ebd8}, {0x30f188,0x30f31c},
    {0x30f5f4,0x30f870}, {0x30fc38,0x30fcbc}, {0x310094,0x3101bc}, {0x310340,0x310408},
};
constexpr NativeMenuStage status_stages[] = {
    {0x2c2afc,0x2c2c30}, {0x2c2d98,0x2c31a0}, {0x2c3240,0x2c3580},
    {0x2c369c,0x2c3894}, {0x2c39fc,0x2c3be0},
};
constexpr NativeMenuStage cards_stages[] = {
    {0x2c65c0,0x2c666c}, {0x2c66e4,0x2c67a0}, {0x2c68c4,0x2c6974},
    {0x2c69fc,0x2c6aac}, {0x2c6b34,0x2c6be4},
};
constexpr NativeMenuStage shop_stages[] = {
    {0x2dbd78,0x2dbe68}, {0x2dbeb4,0x2dbfd0}, {0x2dc058,0x2dc184},
    {0x2dc1b0,0x2dc1f0}, {0x2dc290,0x2dc298}, {0x2dc2bc,0x2dc534},
    {0x2dc5a8,0x2dc5e8}, {0x2dc650,0x2dc770}, {0x2dc810,0x2dc908},
    {0x2dc9f8,0x2dcc08}, {0x2dcc7c,0x2dcc9c}, {0x2dcd3c,0x2dcd44},
    {0x2dcd68,0x2dcee8}, {0x2dcf5c,0x2dcf9c}, {0x2dd004,0x2dd124},
    {0x2dd1c4,0x2dd2bc}, {0x2dd340,0x2dd460},
};
constexpr NativeMenuStage formation_stages[] = {
    {0x2c842c,0x2c8468}, {0x2c866c,0x2c86c0}, {0x2c87f8,0x2c8848}, {0x2c8910,0x2c8a0c},
};
constexpr NativeMenuStage song_magic_stages[] = {{0x2ca980,0x2caaa0}};
constexpr NativeMenuStage help_stages[] = {{0x2cce10,0x2ccecc},{0x2ccf7c,0x2cd160}};
constexpr NativeMenuStage install_stages[] = {{0x310cc4,0x310e6c},{0x311290,0x3113c4},{0x31164c,0x3116f8},{0x311a08,0x311c18},{0x311fe0,0x3120a4},{0x312138,0x312290}};
constexpr NativeMenuSpec native_menu_specs[] = {
    {Owner::install,171248,{0x310754,0x3109f8,0x310a70,0x310a8c},install_stages},
    {Owner::help,9840,{0x2ccad0,0x2ccbec,0x2ccc00,0x2ccc08},help_stages},
    {Owner::song_magic,15520,{0x2ca6f8,0x2ca7a8,0,0x2ca7ec},song_magic_stages},
    {Owner::formation,89984,{0x2c81e4,0x2c82b0,0,0x2c82d8},formation_stages},
    {Owner::equipment,100368,{0x30d89c,0x30daa8,0x30daf4,0x30dafc},equipment_stages},
    {Owner::status,87152,{0x2c24d8,0x2c2714,0x2c2730,0x2c2784},status_stages},
    {Owner::cards,32704,{0x2c63d0,0x2c64d8,0,0x2c6500},cards_stages},
    {Owner::shop,73584,{0x2dbaf0,0x2dbb7c,0x2dbba0,0x2dbba8},shop_stages},
};
const NativeMenuSpec *native_menu_spec(Owner owner) {
    const auto found=std::find_if(std::begin(native_menu_specs),std::end(native_menu_specs),
        [owner](const auto &spec){return spec.owner==owner;});
    return found==std::end(native_menu_specs)?nullptr:found;
}

constexpr std::uint32_t menu_words[][2] = {
    {0x2bf4ec,0x340caf30}, {0x2bf064,0x27bdffe0}, {0x2bf544,0x5600000a},
    {0x2bf5b0,0x240f0001}, {0x2bf5dc,0x0040802d}, {0x2bf6ac,0x0c042162},
    {0x2bf6cc,0x019d6821},
};
bool range(std::span<const std::uint8_t> r, std::uint64_t a, unsigned n) {
    return a && a+n<=r.size() && a+n<=32u*1024u*1024u;
}
std::uint32_t u32(std::span<const std::uint8_t> r, std::uint32_t a) {
    if (!range(r,a,4)) return 0xffffffffu;
    return r[a] | (std::uint32_t(r[a+1])<<8) | (std::uint32_t(r[a+2])<<16) | (std::uint32_t(r[a+3])<<24);
}
unsigned u16(std::span<const std::uint8_t> r, std::uint32_t a) {
    return range(r,a,2) ? r[a] | (unsigned(r[a+1])<<8) : 0xffffu;
}
// Match the retail writer's real memory domains, not just fixture RAM packets.
std::span<const std::uint8_t> art_packet_memory(std::span<const std::uint8_t> ram,
        std::span<const std::uint8_t> scratch, std::uint32_t p, unsigned n) {
    return ps2::at1_battle_pointer::sprite_packet_memory(ram,scratch,p,n);
}
void (*g_art_trace_finish)()=nullptr;
// Read-only PRE128728 diagnostic. Candidate packet != emission/pixel certificate.
// Its EE frame is NOT an acknowledged image ID or the render trace's frame.
std::string art_trace_row(const Cpu &c, std::span<const std::uint8_t> ram,
                          std::uint64_t frame, std::uint64_t sequence, std::span<const std::uint8_t> scratch={}) {
    const auto sp=c.r[29].w[0], part=c.r[19].w[0], packet=c.r[12].w[0], writer=c.r[16].w[0];
    const auto encode=[](std::span<const std::uint8_t> bytes) {
        std::string text;text.reserve(bytes.size()*2);constexpr char digits[]="0123456789abcdef";
        for(const auto b:bytes){text+=digits[b>>4];text+=digits[b&15];}return text;
    };
    const auto hex=[&](std::uint64_t p,unsigned n) {
        return range(ram,p,n)?encode(ram.subspan(static_cast<std::size_t>(p),n)):std::string{};
    };
    const auto stack_word=[&](unsigned off) {return range(ram,std::uint64_t(sp)+off,4)?std::to_string(u32(ram,sp+off)):std::string("null");};
    const auto end=range(ram,writer,4)?u32(ram,writer):0;
    const std::uint64_t bytes=end>=packet?std::uint64_t(end)-packet:0;
    const auto packet_memory=(bytes==112||bytes==176)?art_packet_memory(ram,scratch,packet,static_cast<unsigned>(bytes)):std::span<const std::uint8_t>{};
    const bool shape=packet>=0x100000&&!packet_memory.empty();
    const auto packet_word=[&](unsigned off) {const auto *b=packet_memory.data()+off;return std::uint32_t(b[0])|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);};
    const bool projected=range(ram,std::uint64_t(sp)+128,64);
    bool copies=shape&&projected;
    const unsigned vertices=shape?(bytes==112?2:4):0;
    for(unsigned i=0;i<vertices&&copies;++i)
        copies=packet_word(64+32*i)==u32(ram,sp+128+16*i)&&packet_word(68+32*i)==u32(ram,sp+132+16*i);
    const bool part_ok=range(ram,part,28), bound=u32(ram,0x128728)==0x25ce0001;
    std::ostringstream out;
    out<<"{\"type\":\"sprite\",\"ee_frame\":"<<frame<<",\"sequence\":"<<sequence
       <<",\"pc\":"<<0x128728u<<",\"source_word_ok\":"<<(bound?"true":"false")<<",\"sp\":"<<sp
       <<",\"sprite\":"<<c.r[20].w[0]<<",\"part\":"<<part<<",\"ra\":"<<c.r[31].w[0]
       <<",\"saved_returns\":["<<stack_word(296)<<","<<stack_word(352)<<","<<stack_word(384)
       <<"],\"part_ordinal\":"<<stack_word(208)<<",\"part_count\":"<<stack_word(196)
       <<",\"projected_hex\":\""<<hex(std::uint64_t(sp)+128,64)<<"\",\"part_hex\":\""<<hex(part,28)
       <<"\",\"part_wh\":["<<(part_ok?std::to_string(u16(ram,part+12)):"null")<<","<<(part_ok?std::to_string(u16(ram,part+14)):"null")
       <<"],\"packet\":"<<packet<<",\"writer\":"<<writer<<",\"writer_end\":"<<end
       <<",\"projector_result\":"<<c.r[2].sw[0]<<",\"packet_status\":\""<<(!bound?"unsupported_source":!shape?"no_packet":copies?"candidate":"unsupported_packet")
       <<"\",\"projected_matches\":"<<(copies?"true":"false")<<",\"emission_certificate\":false,\"packet_bytes\":"<<(shape?bytes:0)
       <<",\"packet_hex\":\""<<(shape?encode(packet_memory):std::string{})<<"\"}";
    return out.str();
}
void art_trace_body(const Cpu &c,std::span<const std::uint8_t> ram,std::uint64_t frame,std::span<const std::uint8_t> scratch={}) {
    struct Writer {
        std::string path;std::uint64_t first{},last{},records{};std::FILE *file{};bool enabled{},finished{};
        Writer() {
            const char *p=std::getenv("PS2_AT1_ART_TRACE");if(!p||!*p)return;path=p;
            const char *r=std::getenv("PS2_AT1_ART_TRACE_FRAMES");
            if(r){const std::string value(r);const auto colon=value.find(':');
                if(colon!=std::string::npos){
                    const auto a=std::from_chars(value.data(),value.data()+colon,first);
                    const auto b=std::from_chars(value.data()+colon+1,value.data()+value.size(),last);
                    enabled=a.ec==std::errc{}&&a.ptr==value.data()+colon&&b.ec==std::errc{}&&b.ptr==value.data()+value.size()&&first<=last;
                }
            }
            if(!enabled)std::fprintf(stderr,"[art-trace] disabled: explicit decimal first:last frame interval required\n");
        }
        void close(const char *why) {
            if(file){std::fprintf(file,"{\"type\":\"end\",\"reason\":\"%s\",\"records\":%llu,\"coverage_complete\":false}\n",why,static_cast<unsigned long long>(records));std::fclose(file);file=nullptr;}
            finished=true;
        }
        ~Writer(){close("process_exit");}
        void write(const Cpu &cpu,std::span<const std::uint8_t> bytes,std::uint64_t now,std::span<const std::uint8_t> scratch) {
            if(!enabled||finished||now<first)return;
            if(now>last){close("frame_interval_end");return;}
            if(!file){
                file=std::fopen(path.c_str(),"wbx");
                if(!file){std::fprintf(stderr,"[art-trace] disabled: cannot create exclusive output\n");finished=true;return;}
                std::setvbuf(file,nullptr,_IOFBF,65536);
                std::fprintf(file,"{\"type\":\"header\",\"format\":\"AT1_ART_TRACE01\",\"first\":%llu,\"last\":%llu,\"record_limit\":4096,\"frame_domain\":\"EE clock, not presented image\"}\n",static_cast<unsigned long long>(first),static_cast<unsigned long long>(last));
            }
            const auto row=art_trace_row(cpu,bytes,now,records+1,scratch)+"\n";
            if(std::fwrite(row.data(),1,row.size(),file)!=row.size()){std::fprintf(stderr,"[art-trace] output failure; diagnostic stopped\n");close("output_failure");return;}
            if(++records==4096)close("record_limit");
        }
    };
    static Writer trace;
    g_art_trace_finish=[]{trace.close("session_end");};
    trace.write(c,ram,frame,scratch);
}
void art_trace_finish() {if(g_art_trace_finish)g_art_trace_finish();}
bool same_choice(const at1_pointer::Snapshot &a, const at1_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.menu!=b.menu || a.count!=b.count || a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.selectable!=y.selectable || x.confirmable!=y.confirmable ||
            x.rect.left!=y.rect.left || x.rect.top!=y.rect.top ||
            x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
bool same_menu(const at1_crafting_pointer::Snapshot &a, const at1_crafting_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.count!=b.count || a.craft_guard!=b.craft_guard || a.selector_flags!=b.selector_flags ||
        a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.flags!=y.flags || x.action_id!=y.action_id ||
            x.rect.left!=y.rect.left || x.rect.top!=y.rect.top ||
            x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
}
Coordinator::Coordinator(desktop_input::PointerBridge &t, at1_pointer::Runtime &c,
                         at1_dialogue_pointer::Bridge &d) : transport_(t), choice_(c), dialogue_(d) {}
// Private host lifecycle hook: run_window uses _Exit, so static destructors do
// not close this diagnostic. No public/AOT header or gameplay API is changed.
void finish_diagnostics() {art_trace_finish();}
bool Coordinator::bind_cold_boot(std::string_view hash) {
    if (attempted_) { cancel(); return false; }
    attempted_=true;
    enabled_=choice_.bind_cold_boot(hash);
    dialogue_.bind_boot(enabled_ ? hash : std::string_view{});
    dialogue_.attach(&transport_);
    menu_=at1_crafting_pointer::Bridge(enabled_ ? hash : std::string_view{});
    choice_bridge_=at1_pointer::Bridge(enabled_ ? hash : std::string_view{});
    item_target_=at1_items_target::Bridge(enabled_ ? hash : std::string_view{});
    item_confirm_=at1_items_confirmation::Bridge(enabled_ ? hash : std::string_view{});
    item_tabs_=at1_items_categories::Bridge(enabled_ ? hash : std::string_view{});
    shop_confirm_=at1_shop_pointer::ConfirmationBridge(enabled_ ? hash : std::string_view{});
    quantity_=at1_shop_pointer::QuantityBridge(enabled_ ? hash : std::string_view{});
    shop_=at1_shop_pointer::Bridge(enabled_ ? hash : std::string_view{});
    items_=at1_items_pointer::Bridge(enabled_ ? hash : std::string_view{});
    recipe_=at1_recipe_pointer::Bridge(enabled_ ? hash : std::string_view{});
    battle_=at1_battle_pointer::Bridge(enabled_ ? hash : std::string_view{});
    return enabled_;
}
bool Coordinator::serial(std::uint64_t &v) {
    if (v==std::numeric_limits<std::uint64_t>::max()) { cancel(); return false; }
    ++v; return true;
}
void Coordinator::revoke() {
    title_navigation_=title_collected_=title_draw_={};title_collected_frame_=0;
    extra_navigation_=extra_collected_=extra_draw_={};extra_collected_frame_=0;
    music_navigation_=music_collected_=music_draw_={};music_collected_frame_=0;movie_navigation_=movie_collected_=movie_draw_={};movie_collected_frame_=0;
    at1_system_menu::navigation_revoke();items_navigation_={};main_navigation_={};choice_navigation_={};recipe_navigation_={};battle_navigation_={};save_navigation_={};save_collected_={};save_draw_={};save_collected_frame_=0;equipment_navigation_={};equipment_collected_={};equipment_collected_frame_=0;equipment_draw_scope_=0;equipment_draw_binding_={};
    // Release the previous publisher BEFORE another can acquire the shared queue.
    choice_.set_modal_owner(false);
    at1_system_menu::pointer_revoke();pc_presented_generation_=0;
    dialogue_.deactivate();
    if (owner_!=Owner::none) transport_.clear();
    main_cancel_pending_=false; main_cancel_image_={};
    menu_.cancel(); collected_valid_=presented_valid_=false;
    target_packet_proven_=false;item_target_.cancel();item_target_collected_valid_=item_target_presented_valid_=false;item_target_pending_=-1;
    item_confirm_.cancel();item_confirm_collected_valid_=item_confirm_presented_valid_=false;item_confirm_pending_=-1;
    category_packet_proven_=false;item_tabs_.cancel(); item_tabs_collected_valid_=item_tabs_presented_valid_=false;items_deferred_={};
    items_packet_proven_=recipe_packet_proven_=false;
    shop_confirm_.cancel();shop_confirm_collected_valid_=shop_confirm_presented_valid_=false;shop_confirm_pending_=-1;
    quantity_.cancel();quantity_collected_valid_=quantity_presented_valid_=false;quantity_operand_=quantity_stack_=0;
    shop_.cancel();shop_collected_valid_=shop_presented_valid_=shop_pending_=false;
    items_.cancel(); items_collected_valid_=items_presented_valid_=items_pending_=false;
    recipe_.cancel(); recipe_collected_valid_=recipe_presented_valid_=recipe_pending_=false;
    recipe_update_sp_=0;
    battle_.reset(); battle_collected_valid_=battle_presented_valid_=battle_pending_=false;
    battle_acked_={}; battle_ack_slot_=0;
    choice_bridge_.cancel(); choice_collected_valid_=choice_presented_valid_=false;
    collected_={}; presented_={};
    std::lock_guard lock(mutex_);
    submitted_={};
    grathnode_navigation_={};grathnode_draw_={};
    reyvateil_navigation_={};reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
    gallery_navigation_={};gallery_draw_={};gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
}
void Coordinator::handoff(Owner next) {
    if (next==owner_) return;
    revoke(); owner_=next;
    if (!serial(epoch_)) return;
    dialogue_slot_=0; dialogue_generation_=0;
}
void Coordinator::cancel() {
    enabled_=false; revoke(); item_target_.reset(); owner_=Owner::none;
    choice_.cancel(); dialogue_.bind_boot({});
    shop_.bind({});shop_identity_={};
    items_.reset(); items_identity_={};
    menus_={}; menu_depth_=0; recipe_.reset(); recipe_identity_={};
    save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;
    title_object_=title_entry_stack_=0;title_ready_=title_action_pending_=false;
    extra_object_=extra_entry_stack_=0;extra_parent_scope_=cards_extra_scope_=0;extra_ready_=extra_pending_=false;music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;movie_object_=movie_entry_stack_=0;movie_parent_scope_=0;movie_ready_=movie_mapped_=movie_pending_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;
    framework_={};framework_depth_=0;equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;
    battle_identity_={}; battle_setup_sp_=battle_setup_owner_=battle_turn_=0;
}
void Coordinator::set_environment(bool focus, bool external, bool wide, std::uint64_t revision) {
    const bool available=focus && !external && revision;
    if (available_!=available || viewport_!=revision || widescreen_!=wide) {
        revoke(); owner_=Owner::none;
        serial(epoch_);
    }
    available_=available; viewport_=revision; widescreen_=wide;
}
bool Coordinator::clock_ok(std::uint64_t f) const {
    return f && f<=std::numeric_limits<std::uint32_t>::max() &&
           f==ps2::frame_count() && f==ps2::frames_run();
}
at1_crafting_pointer::Binding Coordinator::main_menu_binding() const noexcept {
    return menu_depth_ ? menus_[menu_depth_-1].binding : at1_crafting_pointer::Binding{};
}
at1_shop_pointer::Binding Coordinator::shop_confirmation_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2 || widescreen_)return {};
    const auto b=keyboard_menu_binding(ram);
    if(!b.object || (b.phase!=1 && b.phase!=7 && b.phase!=14))return {};
    return {b.object,framework_[framework_depth_-1].stack,b.phase,shop_id_,b.generation,b.scope,true};
}
at1_shop_pointer::Binding Coordinator::shop_quantity_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2 || widescreen_)return {};
    const auto b=keyboard_menu_binding(ram);
    if(!b.object || (b.phase!=6 && b.phase!=13))return {};
    return {b.object,framework_[framework_depth_-1].stack,b.phase,shop_id_,b.generation,b.scope,true};
}
at1_shop_pointer::Binding Coordinator::shop_binding(std::span<const std::uint8_t> ram) const {
    if(owner_!=Owner::shop || framework_depth_<2 || widescreen_)return {};
    const auto b=keyboard_menu_binding(ram);
    if(!b.object || (b.phase!=3 && b.phase!=10))return {};
    return {b.object,framework_[framework_depth_-1].stack,b.phase,shop_id_,b.generation,b.scope,true};
}
Coordinator::KeyboardMenuBinding Coordinator::keyboard_menu_binding(std::span<const std::uint8_t> ram) const {
    const auto o=equipment_object_;
    const bool indexed=keyboard_menu_owner_==Owner::cards;
    const bool formation=keyboard_menu_owner_==Owner::formation;
    const bool shop=keyboard_menu_owner_==Owner::shop;
    const auto *spec=native_menu_spec(keyboard_menu_owner_);
    if (!spec || !equipment_ready_ || !o || !framework_depth_ || !range(ram,o,spec->object_bytes)) return {};
    const auto &top=framework_[framework_depth_-1];
    const auto count=spec->stages.size();
    if (top.object!=o || !top.scope || u32(ram,o+8)!=o ||
        u32(ram,o+28)!=count || u16(ram,o)>=count ||
        !u32(ram,o+1032) || u32(ram,o+1032)>16) return {};
    for(unsigned i=0;i<spec->callbacks.size();++i)
        if(u32(ram,o+12+i*4)!=spec->callbacks[i]) return {};
    if(indexed) {
        const bool extra=cards_extra_scope_!=0;const unsigned base=extra?2:0;
        if(framework_depth_<=base)return {};
        const auto &root=framework_[base];
        if(extra) {
            const auto parent=extra_binding(ram,ExtraChild::cards);
            if(!parent.object||parent.scope!=cards_extra_scope_||std::uint64_t(equipment_entry_stack_)+80!=parent.object||
               u32(ram,equipment_entry_stack_)!=0x2d42fc||u32(ram,equipment_entry_stack_+24)!=0x13cd18)return {};
        }
        if(u32(ram,o+32672)!=(extra?1u:0u)||(extra&&u32(ram,o+32688)!=0x2c6d80)||root.object!=o||root.stack!=o||root.caller!=0x2c6d40||root.initial_stage!=0)return {};
        if(framework_depth_==base+1) {if(u16(ram,o)!=0)return {};}
        else if(framework_depth_==base+2) {
            if(std::uint64_t(top.stack)+80!=o||top.caller!=0x2c66b0||top.initial_stage<1||top.initial_stage>4||
               u16(ram,o)!=top.initial_stage||u32(ram,top.stack+16)!=0x13cd18||u32(ram,top.stack-16)!=0x2c66b0)return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::install) {
        const auto &root=framework_[0];
        if(framework_depth_>5 || root.object!=o || root.stack!=o || root.caller!=0x312478 || root.initial_stage!=0 ||
           u16(ram,o)!=framework_depth_-1 || (u32(ram,o+171224)&512)) return {};
        constexpr std::uint32_t callers[]={0x311170,0x3114ec,0x3118a8,0x311e58};
        constexpr unsigned callback_bytes[]={32,48,48,64}, saved_return[]={16,32,32,48};
        for(unsigned i=1;i<framework_depth_;++i) {
            const auto &parent=framework_[i-1], &child=framework_[i];
            if(child.object!=o || child.initial_stage!=i || child.caller!=callers[i-1] ||
               std::uint64_t(child.stack)+48+callback_bytes[i-1]!=parent.stack ||
               u32(ram,child.stack+saved_return[i-1])!=0x13cd18 || u32(ram,child.stack-16)!=child.caller) return {};
        }
    }
    if(keyboard_menu_owner_==Owner::help) {
        const auto &root=framework_[0];
        if(root.object!=o || std::uint64_t(root.stack)+16!=equipment_entry_stack_ || root.caller!=0x2cd308 || root.initial_stage!=0 ||
           u32(ram,equipment_entry_stack_-8)!=0x2bf404) return {};
        if(framework_depth_==1) { if(u16(ram,o)!=0)return {}; }
        else if(framework_depth_==2) {
            if(std::uint64_t(top.stack)+64!=root.stack || top.caller!=0x2ccf34 || top.initial_stage!=1 || u16(ram,o)!=1 ||
               u32(ram,top.stack+8)!=0x13cd18 || u32(ram,top.stack-16)!=0x2ccf34) return {};
        } else return {};
    }
    if(keyboard_menu_owner_==Owner::song_magic) {
        if(framework_depth_!=1 || top.stack+16!=o || top.caller!=0x2cad90 || top.initial_stage!=0 ||
           u32(ram,o+15488)!=0xffffffffu || u32(ram,o-8)!=0x2cadc0) return {};
    }
    if(formation) {
        const auto &root=framework_[0];
        if(root.object!=o || root.stack!=o || root.caller!=0x2c8b6c || root.initial_stage!=0) return {};
        if(framework_depth_==1) { if(u16(ram,o)!=0)return {}; }
        else if(framework_depth_==2) {
            constexpr std::uint32_t callers[]={0x2c85e0,0x2c8610,0x2c8638};
            if(top.initial_stage<1 || top.initial_stage>3 || std::uint64_t(top.stack)+96!=o ||
               top.caller!=callers[top.initial_stage-1] || u16(ram,o)!=top.initial_stage ||
               u32(ram,top.stack+40)!=0x13cd18 || u32(ram,top.stack-16)!=top.caller) return {};
        } else return {};
    }
    if(shop && ((u16(ram,o)!=1 && u16(ram,o)!=3 && u16(ram,o)!=6 && u16(ram,o)!=7 && u16(ram,o)!=10 && u16(ram,o)!=13 && u16(ram,o)!=14) || u16(ram,o+1038)!=shop_id_))return {};
    if(shop && (u16(ram,o)==6 || u16(ram,o)==13)) {
        constexpr unsigned quantity=73360, numeric=quantity+48;
        if(!(u32(ram,o+quantity+84)&0x10000) || !(u32(ram,o+numeric)&1) ||
           static_cast<std::int32_t>(u32(ram,o+numeric+16))<=0 ||
           static_cast<std::int32_t>(u32(ram,o+numeric+4))<static_cast<std::int32_t>(u32(ram,o+numeric+8)) ||
           static_cast<std::int32_t>(u32(ram,o+numeric+4))>static_cast<std::int32_t>(u32(ram,o+numeric+12)))return {};
    }
    for(unsigned i=0;i<count;++i)
        if(u32(ram,o+32+i*4)!=spec->stages[i].initialize ||
           u32(ram,o+432+i*4)!=spec->stages[i].update) return {};
    return {o,equipment_generation_,top.scope,((shop||indexed||formation||keyboard_menu_owner_==Owner::help||keyboard_menu_owner_==Owner::install)?u16(ram,o):0u)|(indexed&&cards_extra_scope_?(0x10000u|(u32(ram,title_object_+2408)<<20)):0u)};
}
std::uint64_t Coordinator::title_load_scope(std::span<const std::uint8_t> ram, std::uint32_t entry_stack) const {
    if(menu_depth_ || framework_depth_!=1) return 0;
    const auto &f=framework_[0];const auto o=f.object;
    if(!f.scope || f.stack!=o || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       std::uint64_t(entry_stack)+80!=o || !range(ram,o,2464) ||
       u32(ram,o+2448)!=0x14377c || u32(ram,o-16)!=0x2d3e60 || u32(ram,entry_stack+16)!=0x13cd18 ||
       u16(ram,o)!=3 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1 || u32(ram,o+2412)!=1) return 0;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)
        if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update) return 0;
    const auto selected=u16(ram,o+2378);
    if(selected>=4 || u32(ram,o+2392+selected*4)!=1) return 0;
    return f.scope;
}
Coordinator::KeyboardMenuBinding Coordinator::title_binding(std::span<const std::uint8_t> ram) const {
    const auto o=title_object_;
    if(!title_ready_ || title_action_pending_ || !o || menu_depth_ || framework_depth_!=1 ||
       !range(ram,o,2464) || std::uint64_t(o)+2464!=title_entry_stack_)return {};
    const auto &f=framework_[0];
    if(f.object!=o || f.stack!=o || !f.scope || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       u32(ram,o+2448)!=0x14377c || u32(ram,o-16)!=0x2d3e60 ||
       u16(ram,o)!=3 || u16(ram,o+2)!=3 || u32(ram,o+2416)>=1800 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)
        if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update)return {};
    if(!range(ram,0xa7720c,1)||!range(ram,0xc3f917,1))return {};
    const bool load=static_cast<std::int8_t>(ram[0xa7720c])>0, extra=(ram[0xc3f917]&1)!=0;
    const unsigned count=2+unsigned(load)+unsigned(extra),w=o+1348;
    if(u32(ram,o+2408)!=count || u16(ram,w+1024)!=count || u16(ram,w+1026)!=1 ||
       u16(ram,w+1028)!=0 || u16(ram,w+1030)>=count || (u16(ram,w+1036)&0x700)!=0x300)return {};
    unsigned row=0;
    if(u32(ram,o+2392+4*row++)!=0)return {};
    if(load && u32(ram,o+2392+4*row++)!=1)return {};
    if(extra && u32(ram,o+2392+4*row++)!=2)return {};
    if(u32(ram,o+2392+4*row)!=3)return {};
    for(unsigned i=0;i<count;++i)if((ram[w+i]&3)!=3)return {};
    // Dynamic availability is immutable for an acknowledged presentation.
    return {o,title_generation_,f.scope,3u|(unsigned(load)<<8)|(unsigned(extra)<<9)};
}
void Coordinator::title_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d3db0) {
        title_ready_=title_action_pending_=false;title_object_=title_entry_stack_=0;
        if(!menu_depth_&&!framework_depth_&&c.r[31].w[0]==0x14377c&&sp>=2464&&!(sp&15)&&range(ram,sp-2464,2464)) {
            if(!serial(title_generation_))return;
            title_entry_stack_=sp;title_object_=sp-2464;
        }
        revoke();
    } else if(pc==0x2d3e54) {
        title_ready_=title_object_&&sp==title_object_&&u32(ram,sp+2448)==0x14377c&&u32(ram,sp+8)==sp;
        revoke();
    } else if(pc==0x2d3e60) {
        if(sp==title_object_){title_ready_=false;title_action_pending_=true;title_object_=title_entry_stack_=0;revoke();}
    } else if(pc==0x2d3c18 || pc==0x2d3d9c) {
        if(title_object_&&c.r[16].w[0]==title_object_&&std::uint64_t(sp)+80==title_object_&&u32(ram,sp+16)==0x13cd18) {
            if(pc==0x2d3c18&&c.r[17].w[0]==1){title_action_pending_=true;revoke();}
            else if(pc==0x2d3d9c&&title_action_pending_){title_action_pending_=false;revoke();}
        }
    }
    frame_boundary(ram);
    if(pc==0x2d3504) {
        title_draw_={};const auto binding=title_binding(ram);
        if(owner_==Owner::title&&binding.object&&c.r[5].w[0]==binding.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==binding.object) {
            title_draw_=binding;title_draw_stack_=sp;
        }
    } else if(pc==0x2d358c) {
        const auto binding=title_binding(ram);
        if(owner_==Owner::title&&binding.object&&title_draw_==binding&&c.r[16].w[0]==binding.object&&
           std::uint64_t(sp)+32==title_draw_stack_&&u32(ram,sp+16)==0x13cd50) {
            title_collected_=binding;title_collected_frame_=collection_token_;
        }
        title_draw_={};
    }
}
std::uint64_t Coordinator::extra_parent_scope(std::span<const std::uint8_t> ram,std::uint32_t entry) const {
    const auto o=title_object_;
    if(!title_ready_ || !title_action_pending_ || !o || menu_depth_ || !framework_depth_ ||
       std::uint64_t(entry)+80!=o || !range(ram,entry,80+2464) || std::uint64_t(o)+2464!=title_entry_stack_)return 0;
    const auto &f=framework_[0];
    if(f.object!=o || f.stack!=o || !f.scope || f.caller!=0x2d3e60 || f.initial_stage!=0 ||
       u32(ram,entry+16)!=0x13cd18 || u32(ram,o-16)!=0x2d3e60 || u32(ram,o+2448)!=0x14377c ||
       u16(ram,o)!=3 || u16(ram,o+2)!=3 || u32(ram,o+8)!=o || u32(ram,o+28)!=4 || u32(ram,o+1032)!=1)return 0;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},{0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+i*4)!=callbacks[i] || u32(ram,o+32+i*4)!=stages[i].initialize || u32(ram,o+432+i*4)!=stages[i].update)return 0;
    if(!range(ram,0xa7720c,1)||!range(ram,0xc3f917,1)||!(ram[0xc3f917]&1))return 0;
    const bool load=static_cast<std::int8_t>(ram[0xa7720c])>0;
    const unsigned count=3+unsigned(load),w=o+1348;
    if(u32(ram,o+2408)!=count || u16(ram,w+1024)!=count || u16(ram,w+1026)!=1 ||
       u16(ram,w+1028)!=0 || u16(ram,w+1030)!=1+unsigned(load) || (u16(ram,w+1036)&0x700)!=0x300)return 0;
    unsigned row=0;if(u32(ram,o+2392+4*row++)!=0)return 0;
    if(load&&u32(ram,o+2392+4*row++)!=1)return 0;
    if(u32(ram,o+2392+4*row++)!=2 || u32(ram,o+2392+4*row)!=3)return 0;
    for(unsigned i=0;i<count;++i)if((ram[w+i]&3)!=3)return 0;
    return f.scope;
}
Coordinator::KeyboardMenuBinding Coordinator::extra_binding(std::span<const std::uint8_t> ram,ExtraChild child) const {
    const bool cards_child=child==ExtraChild::cards,music_child=child==ExtraChild::music,movie_child=child==ExtraChild::movie,gallery_child=child==ExtraChild::gallery,grathnode_child=child==ExtraChild::grathnode,reyvateil_child=child==ExtraChild::reyvateil,has_child=child!=ExtraChild::none;
    const auto o=extra_object_,p=o+1452,w=p+28;
    if(!extra_ready_||(has_child?!extra_pending_:extra_pending_)||!o||
       (has_child?(framework_depth_<2||framework_depth_>(reyvateil_child?5u:cards_child?4u:3u)):framework_depth_!=2)||!range(ram,o,2608)||
       std::uint64_t(o)+2608!=extra_entry_stack_||extra_parent_scope(ram,extra_entry_stack_)!=extra_parent_scope_||!extra_parent_scope_)return {};
    const auto &f=framework_[1];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d43f4||f.initial_stage!=0||u32(ram,o+2592)!=0x2d3d0c||u32(ram,o-16)!=0x2d43f4||
       u16(ram,o)!=0||u16(ram,o+2)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d40d4,0x2d4144,0,0x2d4168};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+i*4)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d41c8||u32(ram,o+432)!=0x2d429c||u32(ram,p)!=0x895e30||
       u32(ram,p+12)!=7||u32(ram,p+16)!=1||u32(ram,p+24)!=o+2532||u16(ram,w+1024)!=7||u16(ram,w+1026)!=1||
       u16(ram,w+1028)!=0||u16(ram,w+1030)>=7||(cards_child&&u16(ram,w+1030)!=0)||(music_child&&u16(ram,w+1030)!=6)||(movie_child&&u16(ram,w+1030)!=5)||(gallery_child&&u16(ram,w+1030)!=4)||(grathnode_child&&u16(ram,w+1030)!=3)||(reyvateil_child&&u16(ram,w+1030)!=1)||(u16(ram,w+1036)&0x700)!=0x700)return {};
    constexpr std::uint32_t labels[]={0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};
    for(unsigned i=0;i<7;++i)if(u16(ram,o+2532+i*8)!=3||u16(ram,o+2534+i*8)!=3||u32(ram,o+2536+i*8)!=labels[i])return {};
    // Parent availability belongs to the immutable presentation identity.
    return {o,extra_generation_,f.scope,u32(ram,title_object_+2408)};
}
Coordinator::KeyboardMenuBinding Coordinator::music_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto o=music_object_;const auto parent=extra_binding(ram,ExtraChild::music);
    if(!music_ready_||!o||!parent.object||parent.scope!=music_parent_scope_||framework_depth_!=3||
       !range(ram,o,4768)||std::uint64_t(o)+4768!=music_entry_stack_||std::uint64_t(music_entry_stack_)+64!=parent.object||
       u32(ram,music_entry_stack_+8)!=0x13cd18||u32(ram,o+4752)!=0x2d435c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d6c4c||f.initial_stage!=0||u32(ram,o-16)!=0x2d6c4c||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d68e0,0x2d6978,0,0x2d699c};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d6a04||u32(ram,o+432)!=0x2d6b54)return {};
    if(require_map) {
        if(!music_mapped_||u16(ram,o+2)!=0||!music_map(ram,true))return {};
        const auto g=o+1040,w=g+58;
        if(u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=music_count_||u16(ram,w+1024)!=music_count_||u16(ram,w+1026)!=1||
           u16(ram,w+1028)!=0||u16(ram,w+1030)>=music_count_||u16(ram,g+1088)>=music_count_||
           (u16(ram,w+1036)&0x700)!=0x700)return {};
    }
    return {o,music_generation_,f.scope,parent.phase};
}
bool Coordinator::music_map(std::span<const std::uint8_t> ram,bool verify) const {
    const auto o=music_object_;if(!o||!range(ram,o,4768)||!range(ram,0xc3f8a8,99)||!range(ram,0x8963d0,99*16))return false;
    const auto count=u32(ram,o+4740);if(!count||count>99||(verify&&count!=music_count_))return false;
    unsigned row=0;
    for(unsigned i=0;i<99;++i)if(ram[0xc3f8a8+i]) {
        if(row>=count||u16(ram,o+4540+2*row)!=i||u16(ram,o+3328+8*row)!=0||u16(ram,o+3330+8*row)!=3)return false;
        const auto label=u32(ram,0x8963d0+16*i),track=u32(ram,0x8963d4+16*i);
        if(!range(ram,label,1)||u32(ram,o+3332+8*row)!=label)return false;
        if(verify&&(music_indices_[row]!=i||music_labels_[row]!=label||music_tracks_[row]!=track))return false;
        ++row;
    }
    if(row!=count)return false;
    return true;
}
void Coordinator::music_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d6bdc) {
        music_ready_=music_mapped_=false;music_object_=music_entry_stack_=0;music_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::music);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d435c&&sp>=4768&&!(sp&15)&&range(ram,sp-4768,4768)&&serial(music_generation_)) {
            music_object_=sp-4768;music_entry_stack_=sp;music_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d6c40) {
        music_ready_=music_object_&&sp==music_object_&&u32(ram,sp+4752)==0x2d435c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d6c54) {
        if(sp==music_object_){music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;revoke();}
    } else if(pc==0x2d6b44) {
        const auto b=music_binding(ram,false);
        // First framework entry and later phase reinitialization have distinct exact returns.
        if(b.object&&c.r[16].w[0]==b.object&&std::uint64_t(sp)+64==b.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            music_mapped_=false;revoke();
            if(music_map(ram,false)&&serial(music_generation_)) {
                music_count_=u32(ram,music_object_+4740);
                for(unsigned row=0;row<music_count_;++row) {
                    const auto index=u16(ram,music_object_+4540+2*row);
                    music_indices_[row]=index;music_labels_[row]=u32(ram,0x8963d0+16*index);music_tracks_[row]=u32(ram,0x8963d4+16*index);
                }
                music_mapped_=true;
            }
        }
    }
    frame_boundary(ram);
    if(pc==0x2d699c) {
        music_draw_={};const auto b=music_binding(ram);
        if(owner_==Owner::music_hall&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){music_draw_=b;music_draw_stack_=sp;}
    } else if(pc==0x2d69f0) {
        const auto b=music_binding(ram);
        if(owner_==Owner::music_hall&&b.object&&music_draw_==b&&c.r[16].w[0]==b.object+1040&&std::uint64_t(sp)+32==music_draw_stack_&&u32(ram,sp+16)==0x13cd50){music_collected_=b;music_collected_frame_=collection_token_;}
        music_draw_={};
    }
}
Coordinator::ReyvateilBinding Coordinator::reyvateil_binding(std::span<const std::uint8_t> ram) const {
    const auto o=reyvateil_object_;const bool detail=framework_depth_==5,child=framework_depth_==4||detail;const unsigned phase=detail?4u:child?1u:0u;const auto parent=extra_binding(ram,ExtraChild::reyvateil);
    if(!reyvateil_ready_||!o||!parent.object||parent.scope!=reyvateil_parent_scope_||(framework_depth_!=3&&!child)||
       !range(ram,o,7168)||std::uint64_t(o)+7168!=reyvateil_entry_stack_||std::uint64_t(reyvateil_entry_stack_)+64!=parent.object||
       u32(ram,reyvateil_entry_stack_+8)!=0x13cd18||u32(ram,o+7152)!=0x2d430c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d5a6c||f.initial_stage!=0||u32(ram,o-16)!=0x2d5a6c||
       u16(ram,o)!=phase||u16(ram,o+2)!=phase||u32(ram,o+8)!=o||u32(ram,o+28)!=6||u32(ram,o+1032)!=(detail?3u:child?2u:1u))return {};
    if(child) {
        const auto &nested=framework_[3];
        if(nested.object!=o||std::uint64_t(nested.stack)+80!=o||nested.caller!=0x2d4ee0||nested.initial_stage!=1||!nested.scope||
           u32(ram,o-56)!=0x13cd18||u32(ram,o-96)!=0x2d4ee0||u16(ram,o+834)!=0)return {};
    }
    if(detail) {
        const auto &nested=framework_[4];
        if(nested.object!=o||std::uint64_t(nested.stack)+160!=o||nested.caller!=0x2d50b0||nested.initial_stage!=4||
           !nested.scope||reyvateil_detail_scope_!=nested.scope||u32(ram,o-144)!=0x13cd18||u32(ram,o-176)!=0x2d50b0||u16(ram,o+836)!=1)return {};
    }
    constexpr std::uint32_t cb[]={0x2d47e8,0x2d4920,0,0x2d4928};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    constexpr std::uint32_t stages[]={0x2d4c8c,0x2d4f18,0x2d5110,0x2d5280,0x2d55bc,0x2d56bc};
    constexpr std::uint32_t updates[]={0x2d4dec,0x2d4fe8,0x2d51dc,0x2d5490,0x2d5668,0x2d58a8};
    for(unsigned i=0;i<6;++i)if(u32(ram,o+32+4*i)!=stages[i]||u32(ram,o+432+4*i)!=updates[i])return {};
    const auto p=o+1452,w=p+28,selected=u16(ram,w+1030),level=u32(ram,o+7136);
    if(ram[p+1070]!=(child?0:128)||ram[p+1071]!=128||ram[p+1072]!=0||u32(ram,p+1076)!=0x3f800000)return {};
    // The original updater maps ordinals to fixed actor IDs, unlike its compacting initializer.
    // Admit only the full, source-proven three-row layout; never reinterpret sparse rows.
    if(u32(ram,p)!=0x417c30||u32(ram,p+12)!=3||u32(ram,p+16)!=1||u32(ram,p+20)!=0||u32(ram,p+24)!=o+3612||
       u16(ram,w+1024)!=3||u16(ram,w+1026)!=1||u16(ram,w+1028)!=0||selected>=3||
       (u16(ram,w+1036)&0x700)!=0x700||u32(ram,o+7076)!=selected||level>(selected==2?5u:10u))return {};
    constexpr unsigned actors[]={1,2,7},labels[]={0x9b1cb0,0x9b1cb8,0x9b1d00};
    for(unsigned i=0;i<3;++i) {
        const auto label=labels[i];
        if(u32(ram,0x6f2028+4*actors[i])!=label)return {};
        if(!range(ram,label,1)||(ram[w+i]&3)!=3||u16(ram,o+3612+8*i)!=3||u16(ram,o+3614+8*i)!=3||u32(ram,o+3616+8*i)!=label)return {};
    }
    unsigned option=0;
    if(child) {
        const auto q=o+2532,v=q+28;option=u16(ram,v+1030);
        if(u32(ram,q)!=0x417c30||u32(ram,q+12)!=3||u32(ram,q+16)!=1||u32(ram,q+20)!=0||u32(ram,q+24)!=o+3636||
           u16(ram,v+1024)!=3||u16(ram,v+1026)!=1||u16(ram,v+1028)!=0||option>=3||(u16(ram,v+1036)&0x700)!=0x700||
           ram[q+1070]!=(detail?0:128)||ram[q+1071]!=128||ram[q+1072]!=0||ram[q+1073]!=128||ram[q+1074]!=0||u32(ram,q+1076)!=0x3f800000)return {};
        constexpr unsigned options[]={0xa3ad20,0xa3ad30,0xa3ad40};
        for(unsigned i=0;i<3;++i)if(u32(ram,0xa3ad50+4*i)!=options[i]||(ram[v+i]&3)!=3||
           u16(ram,o+3636+8*i)!=3||u16(ram,o+3638+8*i)!=3||u32(ram,o+3640+8*i)!=options[i])return {};
    }
    if(detail&&(option!=0||level!=0||u32(ram,o+4372)!=actors[selected]))return {};
    const auto resource=302+selected;
    if(u32(ram,0xc3ee20)!=resource||u32(ram,0xc3ee24)!=resource||!u32(ram,0xc3ee28)||u32(ram,0xc3ee28)>128)return {};
    return {{o,reyvateil_generation_,detail?framework_[4].scope:child?framework_[3].scope:f.scope,parent.phase},selected,level,resource,u32(ram,o+3616),u32(ram,o+3624),u32(ram,o+3632),phase,option};
}
void Coordinator::reyvateil_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d5984) {
        reyvateil_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::reyvateil);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d430c&&sp>=7168&&!(sp&15)&&range(ram,sp-7168,7168)&&serial(reyvateil_generation_)) {
            reyvateil_object_=sp-7168;reyvateil_entry_stack_=sp;reyvateil_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d5a60) {
        reyvateil_ready_=reyvateil_object_&&sp==reyvateil_object_&&u32(ram,sp+7152)==0x2d430c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d5a74) {
        if(sp==reyvateil_object_){reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;revoke();}
    }
    if(pc==0x2d5658) {
        reyvateil_detail_scope_=0;
        const auto o=reyvateil_object_;
        if(o&&framework_depth_==5&&c.r[16].w[0]==o+1036&&std::uint64_t(sp)+224==o&&u32(ram,sp+8)==0x13cca4) {
            const auto &f=framework_[4];
            if(f.object==o&&std::uint64_t(f.stack)+160==o&&f.caller==0x2d50b0&&f.initial_stage==4&&u16(ram,o)==4)
                reyvateil_detail_scope_=f.scope;
        }
        revoke();
    } else if(pc==0x2d56ac&&c.r[2].sw[0]==1) {reyvateil_detail_scope_=0;revoke();}
    // Original update has hidden the option popup before any child dispatch.
    if(pc==0x2d5044)revoke();
    frame_boundary(ram);
    if(pc==0x2d4928) {
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+(b.phase==4?208u:b.phase?128u:48u)==b.source.object) {
            reyvateil_draw_=b;reyvateil_draw_frame_=collection_token_;reyvateil_draw_stack_=sp;reyvateil_draw_context_=c.r[4].w[0];
        }
    } else if(pc==0x1345e8) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+96==reyvateil_draw_stack_&&
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==reyvateil_draw_context_&&u32(ram,sp+16)==0x2d494c&&u32(ram,sp+80)==0x13cd50)
            reyvateil_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=reyvateil_binding(ram);
        if(reyvateil_image_entered_&&owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&std::uint64_t(sp)+176==reyvateil_draw_stack_&&
           c.r[18].w[0]==reyvateil_draw_context_&&u32(ram,sp+72)==0x134ca0&&u32(ram,sp+96)==0x2d494c&&u32(ram,sp+160)==0x13cd50)
            reyvateil_image_complete_=true;
        reyvateil_image_entered_=false;
    } else if(pc==0x2d4b60) {
        const auto b=reyvateil_binding(ram);
        if(owner_==Owner::reyvateil&&b.source.object&&reyvateil_draw_==b&&reyvateil_draw_frame_==collection_token_&&reyvateil_image_complete_&&
           c.r[17].w[0]==b.source.object&&std::uint64_t(sp)+64==reyvateil_draw_stack_&&u32(ram,sp+48)==0x13cd50) {
            reyvateil_collected_=b;reyvateil_collected_frame_=collection_token_;
        }
        reyvateil_draw_={};reyvateil_image_entered_=reyvateil_image_complete_=false;
    }
}
Coordinator::GrathnodeBinding Coordinator::grathnode_binding(std::span<const std::uint8_t> ram) const {
    const auto o=grathnode_object_;const auto parent=extra_binding(ram,ExtraChild::grathnode);
    if(!grathnode_ready_||!o||!parent.object||parent.scope!=grathnode_parent_scope_||framework_depth_!=3||
       !range(ram,o,27920)||std::uint64_t(o)+27920!=grathnode_entry_stack_||std::uint64_t(grathnode_entry_stack_)+64!=parent.object||
       u32(ram,grathnode_entry_stack_+8)!=0x13cd18||u32(ram,o+27904)!=0x2d432c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d68cc||f.initial_stage!=0||u32(ram,o-16)!=0x2d68cc||
       u16(ram,o)!=0||u16(ram,o+2)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d658c,0x2d6620,0,0x2d663c};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d66b4||u32(ram,o+432)!=0x2d66f0)return {};
    const auto q=o+1036,w=q+4,l=o+2192,g=l+16,category=u16(ram,q+1032),count=u16(ram,l+21550),selected=u16(ram,g+1088);
    if(u32(ram,q)!=2||u32(ram,q+1048)!=0x433770||!(u32(ram,q+1148)&1)||category<4||category>7||u32(ram,o+27888)!=category||
       u16(ram,w+1024)!=1||u16(ram,w+1026)!=8||u16(ram,w+1030)!=0||(u16(ram,w+1036)&256)==0)return {};
    for(unsigned i=0;i<8;++i)if((ram[w+i]&3)!=(i<4?0u:3u))return {};
    if(u16(ram,l+4)!=3||count>566||u32(ram,g)!=0x4207b0||u32(ram,g+12)!=10||u32(ram,g+16)!=4||
       u32(ram,g+20)!=4||u32(ram,g+24)!=count||u32(ram,g+32)!=3||u32(ram,g+36)!=l+2304||
       u16(ram,g+1082)!=count||u16(ram,g+1084)!=1||u16(ram,g+1086)!=0||(u16(ram,g+1094)&256)==0||
       (count?selected>=count:selected!=0))return {};
    const auto id=count?std::uint32_t(std::int32_t(std::int16_t(u16(ram,l+20416+2*selected)))):0xffffffffu;
    if((count&&id>=566)||u32(ram,o+27892)!=id)return {};
    return {{o,grathnode_generation_,f.scope,parent.phase},category,count,selected,id};
}
void Coordinator::grathnode_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d685c) {
        grathnode_ready_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::grathnode);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d432c&&sp>=27920&&!(sp&15)&&range(ram,sp-27920,27920)&&serial(grathnode_generation_)) {
            grathnode_object_=sp-27920;grathnode_entry_stack_=sp;grathnode_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d68c0) {
        grathnode_ready_=grathnode_object_&&sp==grathnode_object_&&u32(ram,sp+27904)==0x2d432c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d68d4) {
        if(sp==grathnode_object_){grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;revoke();}
    }
    frame_boundary(ram);
    if(pc==0x2d663c) {
        grathnode_draw_={};
        const auto b=grathnode_binding(ram);
        if(owner_==Owner::grathnode&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.source.object) {
            grathnode_draw_=b;grathnode_draw_frame_=collection_token_;grathnode_draw_stack_=sp;
        }
    } else if(pc==0x2d66a0) {
        const auto b=grathnode_binding(ram);
        if(owner_==Owner::grathnode&&b.source.object&&grathnode_draw_==b&&grathnode_draw_frame_==collection_token_&&
           c.r[16].w[0]==b.source.object+24880&&std::uint64_t(sp)+32==grathnode_draw_stack_&&u32(ram,sp+16)==0x13cd50) {
            grathnode_collected_=b;grathnode_collected_frame_=collection_token_;
        }
        grathnode_draw_={};
    }
}
Coordinator::GalleryBinding Coordinator::gallery_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto o=gallery_object_;const auto parent=extra_binding(ram,ExtraChild::gallery);
    if(!gallery_ready_||!o||!parent.object||parent.scope!=gallery_parent_scope_||framework_depth_!=3||
       !range(ram,o,4160)||std::uint64_t(o)+4160!=gallery_entry_stack_||std::uint64_t(gallery_entry_stack_)+64!=parent.object||
       u32(ram,gallery_entry_stack_+8)!=0x13cd18||u32(ram,o+4144)!=0x2d433c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d766c||f.initial_stage!=0||u32(ram,o-16)!=0x2d766c||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d7128,0x2d7324,0,0x2d7340};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d73e0||u32(ram,o+432)!=0x2d7424)return {};
    GalleryBinding result{{o,gallery_generation_,f.scope,parent.phase}};
    if(require_map) {
        if(!gallery_mapped_||u16(ram,o+2)!=0||!gallery_map(ram,true))return {};
        const auto g=o+1040,selected=u32(ram,o+4016);
        if(selected>=gallery_count_||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=gallery_count_||
           u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328)return {};
        const auto id=gallery_resources_[selected];
        if(id>32767||!range(ram,0xc3ee20,12)||u32(ram,0xc3ee20)!=id||u32(ram,0xc3ee24)!=id
           ||!u32(ram,0xc3ee28)||u32(ram,0xc3ee28)>128)return {};
        result.selected=selected;result.resource=id;result.overlay_hidden=(u32(ram,0xadea28)&32768)!=0;
    }
    return result;
}
bool Coordinator::gallery_map(std::span<const std::uint8_t> ram,bool verify) const {
    const auto o=gallery_object_;if(!o||!range(ram,o,4160)||!range(ram,0xc3f823,60)||!range(ram,0x896b70,60*12))return false;
    const auto count=u32(ram,o+4140);if(!count||count>60||(verify&&count!=gallery_count_))return false;
    unsigned row=0;
    for(unsigned i=0;i<60;++i)if(u16(ram,0x896b76+12*i)==1||ram[0xc3f823+i]) {
        if(row>=count||u16(ram,o+4020+2*row)!=i||u16(ram,o+3328+8*row)!=0||u16(ram,o+3330+8*row)!=3)return false;
        const auto label=u32(ram,0x896b70+12*i),resource=u16(ram,0x896b74+12*i);
        if(!range(ram,label,1)||resource>32767||u32(ram,o+3332+8*row)!=label)return false;
        if(verify&&(gallery_indices_[row]!=i||gallery_labels_[row]!=label||gallery_resources_[row]!=resource||
           gallery_types_[row]!=u16(ram,0x896b76+12*i)||gallery_tails_[row]!=u32(ram,0x896b78+12*i)))return false;
        ++row;
    }
    return row==count;
}
void Coordinator::gallery_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d75f4) {
        gallery_ready_=gallery_mapped_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::gallery);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d433c&&sp>=4160&&!(sp&15)&&range(ram,sp-4160,4160)&&serial(gallery_generation_)) {
            gallery_object_=sp-4160;gallery_entry_stack_=sp;gallery_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d7658) {
        gallery_ready_=gallery_object_&&sp==gallery_object_&&u32(ram,sp+4144)==0x2d433c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d7674) {
        if(sp==gallery_object_){gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;revoke();}
    } else if(pc==0x2d7414) {
        const auto b=gallery_binding(ram,false);
        if(b.source.object&&c.r[16].w[0]==b.source.object+3916&&std::uint64_t(sp)+64==b.source.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            gallery_mapped_=false;revoke();
            if(gallery_map(ram,false)&&serial(gallery_generation_)) {
                gallery_count_=u32(ram,gallery_object_+4140);
                for(unsigned row=0;row<gallery_count_;++row) {
                    const auto i=u16(ram,gallery_object_+4020+2*row);
                    gallery_indices_[row]=i;gallery_labels_[row]=u32(ram,0x896b70+12*i);gallery_resources_[row]=u16(ram,0x896b74+12*i);
                    gallery_types_[row]=u16(ram,0x896b76+12*i);gallery_tails_[row]=u32(ram,0x896b78+12*i);
                }
                gallery_mapped_=true;
            }
        }
    }
    frame_boundary(ram);
    if(pc==0x2d7340) {
        gallery_draw_={};gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&c.r[5].w[0]==b.source.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.source.object) {
            gallery_draw_=b;gallery_draw_frame_=collection_token_;gallery_draw_stack_=sp;gallery_draw_context_=c.r[4].w[0];
        }
    } else if(pc==0x1345e8) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_draw_==b&&gallery_draw_frame_==collection_token_&&std::uint64_t(sp)+64==gallery_draw_stack_&&
           c.r[31].w[0]==0x134ca0&&c.r[4].w[0]==gallery_draw_context_&&u32(ram,sp+16)==0x2d7364&&u32(ram,sp+48)==0x13cd50)
            gallery_image_entered_=true;
    } else if(pc==0x1348a4) {
        const auto b=gallery_binding(ram);
        if(gallery_image_entered_&&owner_==Owner::gallery&&b.source.object&&gallery_draw_==b&&gallery_draw_frame_==collection_token_&&std::uint64_t(sp)+144==gallery_draw_stack_&&
           c.r[18].w[0]==gallery_draw_context_&&u32(ram,sp+72)==0x134ca0&&u32(ram,sp+96)==0x2d7364&&u32(ram,sp+128)==0x13cd50)
            gallery_image_complete_=true;
        gallery_image_entered_=false;
    } else if(pc==0x2d73cc) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_draw_==b&&gallery_draw_frame_==collection_token_&&!b.overlay_hidden&&gallery_image_complete_&&
           c.r[16].w[0]==b.source.object&&std::uint64_t(sp)+32==gallery_draw_stack_&&u32(ram,sp+16)==0x13cd50)
            gallery_overlay_complete_=true;
    } else if(pc==0x2d73d0) {
        const auto b=gallery_binding(ram);
        if(owner_==Owner::gallery&&b.source.object&&gallery_draw_==b&&gallery_draw_frame_==collection_token_&&gallery_image_complete_&&(b.overlay_hidden||gallery_overlay_complete_)&&
           std::uint64_t(sp)+32==gallery_draw_stack_&&u32(ram,sp+16)==0x13cd50) {
            gallery_collected_=b;gallery_collected_frame_=collection_token_;
        }
        gallery_draw_={};gallery_image_entered_=gallery_image_complete_=gallery_overlay_complete_=false;
    }
}
Coordinator::KeyboardMenuBinding Coordinator::movie_binding(std::span<const std::uint8_t> ram,bool require_map) const {
    const auto o=movie_object_;const auto parent=extra_binding(ram,ExtraChild::movie);
    if(!movie_ready_||!o||!parent.object||parent.scope!=movie_parent_scope_||framework_depth_!=3||
       !range(ram,o,4000)||std::uint64_t(o)+4000!=movie_entry_stack_||std::uint64_t(movie_entry_stack_)+64!=parent.object||
       u32(ram,movie_entry_stack_+8)!=0x13cd18||u32(ram,o+3984)!=0x2d434c)return {};
    const auto &f=framework_[2];
    if(f.object!=o||f.stack!=o||!f.scope||f.caller!=0x2d70a4||f.initial_stage!=0||u32(ram,o-16)!=0x2d70a4||
       u16(ram,o)!=0||u32(ram,o+8)!=o||u32(ram,o+28)!=1||u32(ram,o+1032)!=1)return {};
    constexpr std::uint32_t cb[]={0x2d6cd0,0x2d6d5c,0,0x2d6d64};
    for(unsigned i=0;i<4;++i)if(u32(ram,o+12+4*i)!=cb[i])return {};
    if(u32(ram,o+32)!=0x2d6dc4||u32(ram,o+432)!=0x2d6f10)return {};
    if(require_map) {
        if(movie_pending_||!movie_mapped_||u16(ram,o+2)!=0||!movie_map(ram,true))return {};
        const auto g=o+1040,w=g+58;
        if(u32(ram,g+28)!=1||u32(ram,g+36)!=o+3328||u32(ram,g)!=0x434ca0||u32(ram,g+12)!=10||u32(ram,g+24)!=movie_count_||u16(ram,w+1024)!=movie_count_||u16(ram,w+1026)!=1||
           u16(ram,w+1028)!=0||u16(ram,w+1030)>=movie_count_||u16(ram,g+1088)>=movie_count_||
           (u16(ram,w+1036)&0x700)!=0x700)return {};
    }
    return {o,movie_generation_,f.scope,parent.phase};
}
bool Coordinator::movie_map(std::span<const std::uint8_t> ram,bool verify) const {
    const auto o=movie_object_;if(!o||!range(ram,o,4000)||!range(ram,0xc3f887,23)||!range(ram,0x896a00,23*16))return false;
    const auto count=u32(ram,o+3976);if(!count||count>23||(verify&&count!=movie_count_))return false;
    unsigned row=0;
    for(unsigned i=0;i<23;++i)if(i==0||ram[0xc3f887+i]) {
        if(row>=count||u16(ram,o+3928+2*row)!=i||u16(ram,o+3328+8*row)!=0||u16(ram,o+3330+8*row)!=3)return false;
        const auto label=u32(ram,0x896a00+16*i),track=u32(ram,0x896a04+16*i);
        if(!range(ram,label,1)||u32(ram,o+3332+8*row)!=label)return false;
        if(verify&&(movie_indices_[row]!=i||movie_labels_[row]!=label||movie_tracks_[row]!=track||movie_music_[row]!=u32(ram,0x896a08+16*i)||movie_sounds_[row]!=u32(ram,0x896a0c+16*i)))return false;
        ++row;
    }
    if(row!=count)return false;
    return true;
}
void Coordinator::movie_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d7034) {
        movie_ready_=movie_mapped_=movie_pending_=false;movie_object_=movie_entry_stack_=0;movie_parent_scope_=0;
        const auto p=extra_binding(ram,ExtraChild::movie);
        if(p.object&&framework_depth_==2&&std::uint64_t(sp)+64==p.object&&u32(ram,sp+8)==0x13cd18&&
           c.r[31].w[0]==0x2d434c&&sp>=4000&&!(sp&15)&&range(ram,sp-4000,4000)&&serial(movie_generation_)) {
            movie_object_=sp-4000;movie_entry_stack_=sp;movie_parent_scope_=p.scope;
        }
        revoke();
    } else if(pc==0x2d7098) {
        movie_ready_=movie_object_&&sp==movie_object_&&u32(ram,sp+3984)==0x2d434c&&u32(ram,sp+8)==sp;revoke();
    } else if(pc==0x2d70ac) {
        if(sp==movie_object_){movie_object_=movie_entry_stack_=0;movie_parent_scope_=0;movie_ready_=movie_mapped_=movie_pending_=false;revoke();}
    } else if(pc==0x2d6f00) {
        const auto b=movie_binding(ram,false);
        // First framework entry and later phase reinitialization have distinct exact returns.
        if(b.object&&c.r[16].w[0]==b.object&&std::uint64_t(sp)+64==b.object&&
           (u32(ram,sp+8)==0x13cca4||u32(ram,sp+8)==0x13ccdc)) {
            movie_mapped_=false;revoke();
            if(movie_map(ram,false)&&serial(movie_generation_)) {
                movie_count_=u32(ram,movie_object_+3976);
                for(unsigned row=0;row<movie_count_;++row) {
                    const auto index=u16(ram,movie_object_+3928+2*row);
                    movie_indices_[row]=index;movie_labels_[row]=u32(ram,0x896a00+16*index);movie_tracks_[row]=u32(ram,0x896a04+16*index);movie_music_[row]=u32(ram,0x896a08+16*index);movie_sounds_[row]=u32(ram,0x896a0c+16*index);
                }
                movie_mapped_=true;
            }
        }
    } else if(pc==0x2d6f30||pc==0x2d7018) {
        // Suspend before the native media call, even when it does not enter another framework.
        const auto b=movie_binding(ram,false);
        if(b.object&&c.r[17].w[0]==b.object&&std::uint64_t(sp)+80==b.object&&u32(ram,sp+24)==0x13cd18) {
            if(pc==0x2d6f30&&c.r[2].w[0]==1){movie_pending_=true;revoke();}
            else if(pc==0x2d7018&&movie_pending_){movie_pending_=false;revoke();}
        }
    }
    frame_boundary(ram);
    if(pc==0x2d6d64) {
        movie_draw_={};const auto b=movie_binding(ram);
        if(owner_==Owner::movie_theater&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){movie_draw_=b;movie_draw_stack_=sp;}
    } else if(pc==0x2d6db0) {
        const auto b=movie_binding(ram);
        if(owner_==Owner::movie_theater&&b.object&&movie_draw_==b&&c.r[16].w[0]==b.object+1040&&std::uint64_t(sp)+32==movie_draw_stack_&&u32(ram,sp+16)==0x13cd50){movie_collected_=b;movie_collected_frame_=collection_token_;}
        movie_draw_={};
    }
}
void Coordinator::extra_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x2d438c) {
        extra_ready_=extra_pending_=false;extra_object_=extra_entry_stack_=0;extra_parent_scope_=0;
        const auto scope=extra_parent_scope(ram,sp);
        if(scope&&framework_depth_==1&&c.r[31].w[0]==0x2d3d0c&&sp>=2608&&!(sp&15)&&range(ram,sp-2608,2608)) {
            if(!serial(extra_generation_))return;
            extra_object_=sp-2608;extra_entry_stack_=sp;extra_parent_scope_=scope;
        }
        revoke();
    } else if(pc==0x2d43e8) {
        extra_ready_=extra_object_&&sp==extra_object_&&u32(ram,sp+2592)==0x2d3d0c&&u32(ram,sp+8)==sp;
        revoke();
    } else if(pc==0x2d43fc) {
        if(sp==extra_object_){extra_object_=extra_entry_stack_=0;extra_parent_scope_=cards_extra_scope_=0;extra_ready_=extra_pending_=false;music_object_=music_entry_stack_=0;music_parent_scope_=0;music_ready_=music_mapped_=false;movie_object_=movie_entry_stack_=0;movie_parent_scope_=0;movie_ready_=movie_mapped_=movie_pending_=false;gallery_object_=gallery_entry_stack_=0;gallery_parent_scope_=0;gallery_ready_=gallery_mapped_=false;grathnode_object_=grathnode_entry_stack_=0;grathnode_parent_scope_=0;grathnode_ready_=false;reyvateil_object_=reyvateil_entry_stack_=0;reyvateil_parent_scope_=0;reyvateil_detail_scope_=0;reyvateil_ready_=false;revoke();}
    } else if(pc==0x2d42b4||pc==0x2d4378) {
        if(extra_object_&&c.r[16].w[0]==extra_object_&&std::uint64_t(sp)+64==extra_object_&&u32(ram,sp+8)==0x13cd18) {
            if(pc==0x2d42b4&&c.r[2].w[0]==1){extra_pending_=true;revoke();}
            else if(pc==0x2d4378&&extra_pending_){extra_pending_=false;revoke();}
        }
    }
    frame_boundary(ram);
    if(pc==0x2d4168) {
        extra_draw_={};const auto b=extra_binding(ram);
        if(owner_==Owner::title_extra&&b.object&&c.r[5].w[0]==b.object&&c.r[31].w[0]==0x13cd50&&std::uint64_t(sp)+48==b.object){extra_draw_=b;extra_draw_stack_=sp;}
    } else if(pc==0x2d41b4) {
        const auto b=extra_binding(ram);
        if(owner_==Owner::title_extra&&b.object&&extra_draw_==b&&c.r[16].w[0]==b.object+1452&&std::uint64_t(sp)+32==extra_draw_stack_&&u32(ram,sp+16)==0x13cd50){extra_collected_=b;extra_collected_frame_=collection_token_;}
        extra_draw_={};
    }
}
Coordinator::KeyboardMenuBinding Coordinator::save_binding(std::span<const std::uint8_t> ram) const {
    const auto o=save_object_;
    // Slot navigation, or the one source-identified Save overwrite prompt.
    // Other messages, formatting, I/O progress and alternate entry modes stay closed.
    if(!save_ready_ || !save_entry_stack_ || !save_loop_stack_ ||
       (save_title_scope_ ? title_load_scope(ram,save_entry_stack_)!=save_title_scope_ : framework_depth_!=0) ||
       !range(ram,o,63104) || u32(ram,save_global_)!=o ||
       (save_mode_!=2 && save_mode_!=3) || u16(ram,o+63078)!=save_mode_ || u16(ram,o+63090)>=12 ||
       (u32(ram,o+63096)&2) || u32(ram,save_entry_stack_-(save_mode_==2?16:8))!=save_caller_ ||
       u32(ram,save_loop_stack_+24)!=(save_mode_==2?0x30c438u:0x30c548u)) return {};
    const auto phase=u16(ram,o+63076);
    if(phase!=2) {
        const auto w=o+308;
        if(save_mode_!=3 || phase!=10 || u16(ram,o+63080)!=17 ||
           u32(ram,w)!=0x417c30 || u32(ram,w+12)!=2 || u32(ram,w+16)!=1 || u32(ram,w+24)!=o+1388 ||
           u16(ram,w+1052)!=2 || u16(ram,w+1054)!=1 || u16(ram,w+1058)>=2 ||
           !(u16(ram,w+1064)&256) || !ram[w+1070] ||
           u16(ram,o+1388)!=3 || u16(ram,o+1390)!=3 || u32(ram,o+1392)!=0xa80000-26056 ||
           u16(ram,o+1396)!=3 || u16(ram,o+1398)!=3 || u32(ram,o+1400)!=0xa80000-26048) return {};
    }
    // A slot ACK cannot authenticate the overwrite popup, or vice versa.
    return {o,save_generation_,save_loop_stack_,save_mode_|(phase<<8)|(save_title_scope_?0x10000u:0u)};
}
void Coordinator::save_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0];
    if(pc==0x30c4e8 || pc==0x30c3e0) {
        const bool load=pc==0x30c3e0;
        save_mode_=load?2:3;save_caller_=0;save_title_scope_=0;
        save_ready_=false;save_object_=save_entry_stack_=save_global_=save_loop_stack_=0;
        const bool ingame=menu_depth_ && c.r[31].w[0]==(load?0x2bf34cu:0x2bf33cu) &&
            std::uint64_t(sp)+32==menus_[menu_depth_-1].stack;
        const auto title=load && c.r[31].w[0]==0x2d3ca4 ? title_load_scope(ram,sp) : 0;
        if((ingame || title) && sp>=(load?64u:48u) && !(sp&15) && c.r[28].w[0]>=20544 &&
           range(ram,c.r[28].w[0]-20544,4)) {
            if(!serial(save_generation_))return;
            save_entry_stack_=sp;save_global_=c.r[28].w[0]-20544;
            save_caller_=c.r[31].w[0];save_title_scope_=title;
        }
        revoke();
    } else if(pc==0x30c0f0) {
        const auto object=u32(ram,save_global_);
        if(save_entry_stack_ && std::uint64_t(sp)+(save_mode_==2?64:48)==save_entry_stack_ &&
           c.r[28].w[0]>=20544 && c.r[28].w[0]-20544==save_global_ &&
           u32(ram,save_entry_stack_-(save_mode_==2?16:8))==save_caller_ &&
           u32(ram,sp+24)==(save_mode_==2?0x30c438u:0x30c548u) &&
           object && !(object&15) && range(ram,object,63104)) {
            save_object_=object;save_loop_stack_=sp;save_ready_=true;
        } else {save_ready_=false;save_object_=save_loop_stack_=0;}
    } else if(pc==0x30c34c && sp==save_loop_stack_) {
        save_ready_=false;revoke();
    } else if(((pc==0x30c578 && save_mode_==3) || (pc==0x30c4d4 && save_mode_==2)) &&
              std::uint64_t(sp)+(save_mode_==2?32:16)==save_entry_stack_) {
        save_ready_=false;save_object_=save_global_=save_entry_stack_=save_loop_stack_=save_caller_=0;save_title_scope_=0;revoke();
    }
    frame_boundary(ram);
    if(pc==0x30c314) {
        save_draw_={};const auto b=save_binding(ram);
        if(owner_==Owner::save_slots && b.object && sp==save_loop_stack_ &&
           c.r[28].w[0]-20544==save_global_ && c.r[18].w[0]==0xade9c0)save_draw_=b;
    } else if(pc==0x30c334) {
        const auto b=save_binding(ram);
        if(owner_==Owner::save_slots && b.object && save_draw_==b && sp==save_loop_stack_ &&
           c.r[28].w[0]-20544==save_global_ && c.r[18].w[0]==0xade9c0) {
            save_collected_=b;save_collected_frame_=collection_token_;
        }
        save_draw_={};
    }
}
void Coordinator::menu_keyboard_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    constexpr std::uint32_t sites[][2]={{0x2d5984,0x27bde400},{0x2d5a60,0x3a0202d},{0x2d5a74,0xdfbf1bf0},{0x2d4928,0x27bdffc0},{0x2d4b60,0xdfb00010},{0x2d5044,0x862e0e06},{0x2d5658,0xdfb00000},{0x2d56ac,0xdfb00000},{0x2d685c,0x27bd92f0},{0x2d68c0,0x3a0202d},{0x2d68d4,0xdfbf6d00},{0x2d663c,0x27bdffe0},{0x2d66a0,0xdfb00000},{0x2d75f4,0x27bdefc0},{0x2d7658,0x8faf102c},{0x2d7674,0xdfbf1030},{0x2d7414,0xdfb00000},{0x2d7340,0x27bdffe0},{0x2d73cc,0xdfb00000},{0x2d73d0,0xdfb10008},{0x1345e8,0x27bdffb0},{0x1348a4,0xdfb10008},{0x2d7034,0x27bdf060},{0x2d7098,0x3a0202d},{0x2d70ac,0xdfbf0f90},{0x2d6f00,0xdfb00000},{0x2d6d64,0x27bdffe0},{0x2d6db0,0xdfb00000},{0x2d6f30,0x240f0002},{0x2d7018,0x1c0102d},{0x2d6bdc,0x27bded60},{0x2d6c40,0x3a0202d},{0x2d6c54,0xdfbf1290},{0x2d6b44,0xdfb00000},{0x2d699c,0x27bdffe0},{0x2d69f0,0xdfb00000},{0x2d3db0,0x27bdf660},{0x2d3e54,0x3a0202d},{0x2d3e60,0xc04f36e},{0x2d3c18,0x240f0001},{0x2d3d9c,0xdfb00000},{0x2d3504,0x27bdffe0},{0x2d358c,0x8e0f0970},{0x310588,0x3c0c0001},{0x3105ec,0x3c0f0001},
        {0x310604,0x3c0c0001},{0x13cc38,0x27bdffd0},{0x13cd68,0x25efffff},
        {0x30dafc,0x27bdffe0},{0x30dc90,0xdfb00000},
        {0x2c3d34,0x3c0c0001},{0x2c3d98,0x03a0202d},{0x2c3e24,0x3c0c0001},
        {0x2c2784,0x27bdffc0},{0x2c2a5c,0xdfb00000},
        {0x30c3e0,0x27bdffe0},{0x30c4d4,0xdfb00000},{0x30c4e8,0x27bdfff0},{0x30c0f0,0x8f8fafc0},{0x30c314,0x0c0c2fec},
        {0x30c334,0x0c041ad4},{0x30c34c,0x0c042162},{0x30c578,0xdfb00000},
        {0x312400,0x3c0c0002},{0x31246c,0x03a0202d},{0x312480,0x3c0c0002},{0x310a8c,0x27bdffe0},{0x310bb0,0xdfb00000},
        {0x2cd268,0x27bdfff0},{0x2cd280,0x0040802d},{0x2cd2fc,0x0200202d},{0x2cd308,0x0c0400f0},{0x2ccc08,0x27bdffe0},{0x2ccdfc,0xdfb00000},
        {0x2cada8,0x27bdc360},{0x2cad84,0x0200202d},{0x2cadc0,0xdfbf3c90},{0x2ca7ec,0x27bdffe0},{0x2ca870,0xdfb00000},
        {0x2c8aa0,0x3c0c0001},{0x2c8b00,0x03a0202d},{0x2c8b74,0x3c0c0001},
        {0x2c82d8,0x27bdffe0},{0x2c8380,0xdfb00000},{0x2c6c6c,0x27bd8040},{0x2c6cbc,0x03a0202d},{0x2c6d48,0xdfbf7fb0},
        {0x2c6500,0x27bdffe0},{0x2c65ac,0xdfb00000},{0x2dd488,0x3c0c0001},{0x2dd4f8,0x0c06616a},{0x2dd6c0,0x3c0c0001},
        {0x2dbba8,0x27bdffe0},{0x2dbd68,0xdfb10008},{0x2d438c,0x27bdf5d0},{0x2d43e8,0x3a0202d},{0x2d43fc,0xdfbf0a20},{0x2d42b4,0x240f0002},{0x2d4378,0x1c0102d},{0x2d4168,0x27bdffe0},{0x2d41b4,0xdfb00000}};
    const auto site=std::find_if(std::begin(sites),std::end(sites),[&](const auto &s){return s[0]==pc;});
    if(site==std::end(sites) || u32(ram,pc)!=(*site)[1]){cancel();return;}
    if(pc==0x2d5984||pc==0x2d5a60||pc==0x2d5a74||pc==0x2d4928||pc==0x2d4b60||pc==0x2d5044||pc==0x2d5658||pc==0x2d56ac){reyvateil_observe(c,pc,ram);return;}
    if((pc==0x1345e8||pc==0x1348a4)&&owner_==Owner::reyvateil){reyvateil_observe(c,pc,ram);return;}
    if(pc==0x2d685c||pc==0x2d68c0||pc==0x2d68d4||pc==0x2d663c||pc==0x2d66a0){grathnode_observe(c,pc,ram);return;}
    if(pc==0x2d75f4||pc==0x2d7658||pc==0x2d7674||pc==0x2d7414||pc==0x2d7340||pc==0x2d73cc||pc==0x2d73d0||pc==0x1345e8||pc==0x1348a4){gallery_observe(c,pc,ram);return;}
    if(pc==0x2d7034||pc==0x2d7098||pc==0x2d70ac||pc==0x2d6f00||pc==0x2d6d64||pc==0x2d6db0||pc==0x2d6f30||pc==0x2d7018){movie_observe(c,pc,ram);return;}
    if(pc==0x2d6bdc||pc==0x2d6c40||pc==0x2d6c54||pc==0x2d6b44||pc==0x2d699c||pc==0x2d69f0){music_observe(c,pc,ram);return;}
    if(pc==0x2d438c || pc==0x2d43e8 || pc==0x2d43fc || pc==0x2d42b4 || pc==0x2d4378 || pc==0x2d4168 || pc==0x2d41b4){extra_observe(c,pc,ram);return;}
    if(pc==0x2d3db0 || pc==0x2d3e54 || pc==0x2d3e60 || pc==0x2d3c18 || pc==0x2d3d9c || pc==0x2d3504 || pc==0x2d358c) {title_observe(c,pc,ram);return;}
    if(pc==0x30c3e0 || pc==0x30c4d4 || pc==0x30c4e8 || pc==0x30c0f0 || pc==0x30c314 || pc==0x30c334 || pc==0x30c34c || pc==0x30c578) {
        save_observe(c,pc,ram);return;
    }
    const auto sp=c.r[29].w[0];
    if(pc==0x2c6c6c) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::cards;cards_extra_scope_=0;
        const auto parent=extra_binding(ram,ExtraChild::cards);
        const bool extra=parent.object&&framework_depth_==2&&c.r[4].w[0]==1&&c.r[31].w[0]==0x2c6d80&&
            std::uint64_t(sp)+80==parent.object&&u32(ram,sp)==0x2d42fc&&u32(ram,sp+24)==0x13cd18;
        const bool ingame=menu_depth_&&!framework_depth_&&c.r[4].w[0]==0&&c.r[31].w[0]==0x2c6d64&&
            std::uint64_t(sp)+48==menus_[menu_depth_-1].stack&&u32(ram,sp)==0x2bf3d4;
        if((extra||ingame)&&sp>=32704&&!(sp&15)&&range(ram,sp-32704,32704)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-32704;cards_extra_scope_=extra?parent.scope:0;
        }
        revoke();
    } else if(pc==0x2c6cbc) {
        const bool extra=cards_extra_scope_!=0;
        equipment_ready_=keyboard_menu_owner_==Owner::cards&&equipment_object_&&sp==equipment_object_&&
            u32(ram,sp+8)==sp&&u32(ram,sp+24)==0x2c6500&&u32(ram,sp+32672)==(extra?1u:0u)&&
            u32(ram,equipment_entry_stack_-16)==(extra?0x2c6d80u:0x2c6d64u)&&u32(ram,equipment_entry_stack_)==(extra?0x2d42fcu:0x2bf3d4u);
    } else if(pc==0x2dd488) {
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;keyboard_menu_owner_=Owner::shop;
        const auto parent=c.r[16].w[0], stage=u16(ram,parent);
        if(framework_depth_ && c.r[31].w[0]==0x2e4bfc && sp>=73584 && !(sp&15) &&
           framework_[framework_depth_-1].object==parent && std::uint64_t(sp)+64==framework_[framework_depth_-1].stack &&
           range(ram,parent,2290) && stage<100 && u32(ram,parent+432+stage*4)==0x2e4bd4 &&
           u32(ram,sp+8)==0x13cd18 && u32(ram,0x2e4bd4)==0x27bdfff0 && u32(ram,0x2e4bf4)==0x0c0b7522 &&
           std::uint16_t(c.r[4].w[0])==u16(ram,parent+2288) && range(ram,sp-73584,73584)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-73584;shop_id_=std::uint16_t(c.r[4].w[0]);
        }
        revoke();
    } else if(pc==0x2dd4f8) {
        equipment_ready_=keyboard_menu_owner_==Owner::shop && equipment_object_ && sp==equipment_object_ &&
            u32(ram,sp+8)==sp && u32(ram,sp+24)==0x2dbba8 && u32(ram,equipment_entry_stack_-8)==0x2e4bfc;
    } else if(pc==0x312400) {
        keyboard_menu_owner_=Owner::install;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=171248 && !(sp&15) && c.r[31].w[0]==0x2bf468 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-171248,171248)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-171248;
        }
    } else if(pc==0x31246c) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::install && o && sp==o && u32(ram,o+8)==o &&
            u32(ram,o+24)==0x310a8c && u32(ram,equipment_entry_stack_-16)==0x2bf468 && !(u32(ram,o+171224)&512);
    } else if(pc==0x2cd268) {
        keyboard_menu_owner_=Owner::help;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=16 && !(sp&15) && c.r[31].w[0]==0x2bf404 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack) equipment_entry_stack_=sp;
        revoke();
    } else if(pc==0x2cd280) {
        const auto o=c.r[2].w[0];
        if(keyboard_menu_owner_==Owner::help && equipment_entry_stack_ && std::uint64_t(sp)+16==equipment_entry_stack_ &&
           c.r[31].w[0]==0x2cd280 && u32(ram,sp+8)==0x2bf404 && o && !(o&15) && range(ram,o,9840)) {
            if(!serial(equipment_generation_))return;
            equipment_object_=o;
        } else {equipment_object_=equipment_entry_stack_=0;equipment_ready_=false;}
    } else if(pc==0x2cd2fc) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::help && o && std::uint64_t(sp)+16==equipment_entry_stack_ &&
            c.r[16].w[0]==o && u32(ram,sp+8)==0x2bf404 && u32(ram,o+8)==o && u32(ram,o+24)==0x2ccc08;
    } else if(pc==0x2cd308) {
        if(keyboard_menu_owner_==Owner::help && std::uint64_t(sp)+16==equipment_entry_stack_ && c.r[16].w[0]==equipment_object_) {
            equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;revoke();
        }
    } else if(pc==0x2cada8) {
        keyboard_menu_owner_=Owner::song_magic;equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        if(menu_depth_ && sp>=15520 && !(sp&15) && c.r[31].w[0]==0x2bf3b4 &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-15520,15520)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-15520;
        }
    } else if(pc==0x2cad84) {
        const auto o=equipment_object_;
        equipment_ready_=keyboard_menu_owner_==Owner::song_magic && o && std::uint64_t(sp)+16==o &&
            c.r[16].w[0]==o && u32(ram,o+8)==o && u32(ram,o+24)==0x2ca7ec &&
            u32(ram,equipment_entry_stack_-16)==0x2bf3b4 && u32(ram,o-8)==0x2cadc0 && u32(ram,o+15488)==0xffffffffu;
    } else if(pc==0x310588 || pc==0x2c3d34 || pc==0x2c8aa0) {
        const bool status=pc==0x2c3d34, formation=pc==0x2c8aa0;
        keyboard_menu_owner_=formation?Owner::formation:status?Owner::status:Owner::equipment;
        const unsigned size=native_menu_spec(keyboard_menu_owner_)->object_bytes;
        const unsigned caller=formation?0x2bf3e4:status?0x2bf3c4:0x2bf3a4;
        equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;
        // Only actual Equipment ID6, Formation ID7 or Status ID8 dispatch from the native main menu.
        // A source draw, reused address or other call site cannot create it.
        if(menu_depth_ && sp>=size && !(sp&15) && c.r[31].w[0]==caller &&
           std::uint64_t(sp)+32==menus_[menu_depth_-1].stack && range(ram,sp-size,size)) {
            if(!serial(equipment_generation_))return;
            equipment_entry_stack_=sp;equipment_object_=sp-size;
        }
    } else if(pc==0x3105ec || pc==0x2c3d98 || pc==0x2c8b00) {
        const bool status=pc==0x2c3d98, formation=pc==0x2c8b00;
        if(keyboard_menu_owner_==(formation?Owner::formation:status?Owner::status:Owner::equipment) && equipment_object_ && sp==equipment_object_ &&
           u32(ram,sp+8)==sp && u32(ram,sp+24)==(formation?0x2c82d8u:status?0x2c2784u:0x30dafcu) &&
           u32(ram,equipment_entry_stack_-16)==(formation?0x2bf3e4u:status?0x2bf3c4u:0x2bf3a4u)) equipment_ready_=true;
        else {equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x310604 || pc==0x2c3e24 || pc==0x2dd6c0 || pc==0x2c6d48 || pc==0x2c8b74 || pc==0x2cadc0 || pc==0x312480) {
        if(sp==equipment_object_){equipment_ready_=false;equipment_object_=equipment_entry_stack_=0;}
    } else if(pc==0x13cc38) {
        // Observe ALL native framework frames. Unknown nested modals block the
        // equipment owner rather than inheriting its keyboard authorization.
        const auto object=c.r[4].w[0];
        if(framework_depth_==framework_.size() || (sp&15) || sp<48 ||
           !range(ram,sp-48,48) || !range(ram,object,1036) ||
           (framework_depth_ && sp>=framework_[framework_depth_-1].stack)) {cancel();return;}
        if(!serial(framework_serial_))return;
        framework_[framework_depth_++]={object,sp,framework_serial_,c.r[31].w[0],c.r[5].w[0]};
        revoke();
    } else if(pc==0x13cd68) {
        if(framework_depth_) {
            const auto &top=framework_[framework_depth_-1];
            if(top.object!=c.r[16].w[0] || std::uint64_t(sp)+48!=top.stack){cancel();return;}
            framework_[--framework_depth_]={};revoke();
        }
    }
    frame_boundary(ram);
    if(pc==0x30dafc || pc==0x2c2784 || pc==0x2dbba8 || pc==0x2c6500 || pc==0x2c82d8 || pc==0x2ca7ec || pc==0x2ccc08 || pc==0x310a8c) {
        equipment_draw_scope_=0;equipment_draw_binding_={};
        const auto binding=keyboard_menu_binding(ram);
        if((pc==0x310a8c || pc==0x310bb0)==(keyboard_menu_owner_==Owner::install) && (pc==0x2ccc08 || pc==0x2ccdfc)==(keyboard_menu_owner_==Owner::help) && (pc==0x2ca7ec || pc==0x2ca870)==(keyboard_menu_owner_==Owner::song_magic) && (pc==0x2c82d8 || pc==0x2c8380)==(keyboard_menu_owner_==Owner::formation) && (pc==0x2c6500 || pc==0x2c65ac)==(keyboard_menu_owner_==Owner::cards) && (pc==0x2dbba8 || pc==0x2dbd68)==(keyboard_menu_owner_==Owner::shop) && (pc==0x2c2784 || pc==0x2c2a5c)==(keyboard_menu_owner_==Owner::status) && owner_==keyboard_menu_owner_ && (native_menu_spec(owner_)!=nullptr) && binding.object && c.r[5].w[0]==binding.object &&
           c.r[31].w[0]==0x13cd50 && std::uint64_t(sp)+48==framework_[framework_depth_-1].stack) {
            equipment_draw_scope_=binding.scope;equipment_draw_binding_=binding;equipment_draw_stack_=sp;
        }
    } else if(pc==0x30dc90 || pc==0x2c2a5c || pc==0x2dbd68 || pc==0x2c65ac || pc==0x2c8380 || pc==0x2ca870 || pc==0x2ccdfc || pc==0x310bb0) {
        const bool status=pc==0x2c2a5c, shop=pc==0x2dbd68, indexed=pc==0x2c65ac, formation=pc==0x2c8380, song=pc==0x2ca870, help=pc==0x2ccdfc, install=pc==0x310bb0;
        const auto binding=keyboard_menu_binding(ram);
        if((pc==0x310a8c || pc==0x310bb0)==(keyboard_menu_owner_==Owner::install) && (pc==0x2ccc08 || pc==0x2ccdfc)==(keyboard_menu_owner_==Owner::help) && (pc==0x2ca7ec || pc==0x2ca870)==(keyboard_menu_owner_==Owner::song_magic) && (pc==0x2c82d8 || pc==0x2c8380)==(keyboard_menu_owner_==Owner::formation) && (pc==0x2c6500 || pc==0x2c65ac)==(keyboard_menu_owner_==Owner::cards) && (pc==0x2dbba8 || pc==0x2dbd68)==(keyboard_menu_owner_==Owner::shop) && (pc==0x2c2784 || pc==0x2c2a5c)==(keyboard_menu_owner_==Owner::status) && owner_==keyboard_menu_owner_ && (native_menu_spec(owner_)!=nullptr) && binding.object && equipment_draw_binding_==binding && equipment_draw_scope_==binding.scope &&
           (shop?c.r[17].w[0]==0xade9c0:c.r[(indexed||formation||help)?16:status?18:17].w[0]==binding.object) && std::uint64_t(sp)+(status?64:32)==equipment_draw_stack_ &&
           u32(ram,sp+((shop||indexed||formation||song||help||install)?16:status?40:24))==0x13cd50) {
            equipment_collected_=binding;equipment_collected_frame_=collection_token_;
        }
        equipment_draw_scope_=0;equipment_draw_binding_={};
    }
}
void Coordinator::refresh(std::span<const std::uint8_t> ram, bool start_collection) {
    const auto env=transport_.environment();
    if (env.published) set_environment(env.focused,env.external,env.widescreen,env.viewport_revision);
    const auto frame=ps2::frame_count();

    if (!enabled_ || !available_ || !clock_ok(frame)) { handoff(Owner::none); return; }
    if (frame!=frame_) {
        if (frame<frame_) { cancel(); return; }
        frame_=frame;
    }
    if (start_collection && collection_token_!=frame+1) {
        collection_token_=frame+1; shop_confirm_collected_valid_=false;quantity_collected_valid_=false;shop_collected_valid_=false;item_target_collected_valid_=item_confirm_collected_valid_=item_tabs_collected_valid_=items_collected_valid_=collected_valid_=choice_collected_valid_=recipe_collected_valid_=battle_collected_valid_=false;
        dialogue_.begin_frame(collection_token_);
        save_collected_={};save_collected_frame_=0;equipment_collected_={};equipment_collected_frame_=0;title_collected_={};title_collected_frame_=0;extra_collected_={};extra_collected_frame_=0;music_collected_={};music_collected_frame_=0;movie_collected_={};movie_collected_frame_=0;gallery_collected_={};gallery_collected_frame_=0;grathnode_collected_={};grathnode_collected_frame_=0;reyvateil_collected_={};reyvateil_collected_frame_=0;
    }
    Owner next=Owner::none;
    std::uint32_t slot=0; std::uint64_t generation=0;
    const auto items=items_.binding();
    if (!(items==items_identity_)) {
        revoke(); serial(epoch_); items_identity_=items;
    }
    const auto recipe=recipe_.binding();
    if (!(recipe==recipe_identity_)) {
        revoke(); serial(epoch_); recipe_identity_=recipe;
    }
    const auto battle_owner=u32(ram,0x863dd0);
    const bool in_battle=range(ram,battle_owner,0x1b2ba0) && !(battle_owner&15);
    const auto b=battle_identity_;
    if (b.owner && (!in_battle || battle_owner!=b.owner ||
        (b.active && (!range(ram,b.actor,35904) || !ram[b.actor+35817] ||
         u32(ram,b.actor+32)!=0 || u32(ram,b.actor+36)!=battle_turn_ ||
         u32(ram,b.owner+0xcd224)!=battle_turn_)))) {
        revoke(); serial(epoch_); battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
    }
    const auto title=title_binding(ram);
    const auto extra=extra_binding(ram);
    const auto music=music_binding(ram);
    const auto movie=movie_binding(ram);
    const auto gallery=gallery_binding(ram);
    const auto grathnode=grathnode_binding(ram);
    const auto reyvateil=reyvateil_binding(ram);
    const auto save=save_binding(ram);
    const auto equipment=keyboard_menu_binding(ram);
    if (at1_system_menu::pointer_live()) next=Owner::pc_page;
    else if(items.active) {
        // An allocated Items frame blocks its hidden parent even during a
        // category transition or nested target dialog. Only proven main phase
        // can collect pointer geometry; other phases fail closed.
        const auto target=item_target_.binding();
        if(target.generation && target.parent==items) {
            if(at1_items_target::active(ram,target))next=Owner::items_target;
            // Allocated target and nested error phases block the hidden parent.
        } else if(at1_items_confirmation::active(ram,items))next=Owner::items_confirmation;
        else if(items_.active(ram)||at1_items_categories::active(ram,items)) next=Owner::items;
    }
    else if(save_entry_stack_) {
        // A hidden parent must not inherit keys during Save prompts/progress.
        if(save.object)next=Owner::save_slots;
    }
    else if(extra_object_) {
        if(cards_extra_scope_&&keyboard_menu_owner_==Owner::cards&&equipment.object)next=Owner::cards;
        else if(music.object)next=Owner::music_hall;
        else if(movie.object)next=Owner::movie_theater;
        else if(gallery.source.object)next=Owner::gallery;
        else if(grathnode.source.object)next=Owner::grathnode;
        else if(reyvateil.source.object)next=Owner::reyvateil;
        else if(extra.object)next=Owner::title_extra;
    }
    else if(title_object_) {
        if(title.object)next=Owner::title; // suspended child cannot borrow the title lease
    }
    else if(keyboard_menu_owner_==Owner::help && equipment_entry_stack_) {
        if(equipment.object)next=Owner::help; // pending allocator/constructor cannot expose the hidden main menu
    }
    else if((keyboard_menu_owner_==Owner::shop || keyboard_menu_owner_==Owner::cards || (keyboard_menu_owner_==Owner::formation || keyboard_menu_owner_==Owner::song_magic || keyboard_menu_owner_==Owner::help || keyboard_menu_owner_==Owner::install)) && equipment_object_) {
        if(equipment.object)next=keyboard_menu_owner_; // unsupported source phase blocks background owners
    }
    else if (equipment.object) next=keyboard_menu_owner_;
    else if(widescreen_) {
        // Keyboard admission needs the source lifetime and render ACK, not a
        // guessed screen-space hit map. Supported list pointers separately require
        // actual packet geometry and the presented aspect proof.
        if (recipe.active) next=Owner::recipe;
        else if (menu_depth_) {
            if (main_menu_binding().active) next=Owner::main_menu;
        } else if (in_battle && battle_identity_.active &&
                   (battle_identity_.stage==at1_battle_pointer::Stage::command ||
                    battle_identity_.stage==at1_battle_pointer::Stage::target)) next=Owner::battle;
        if (next==Owner::none) { handoff(Owner::none);return; }
    }
    else if (recipe.active) next=Owner::recipe;
    else if (menu_depth_) {
        if (main_menu_binding().active) next=Owner::main_menu;
        // Native dispatcher/recursion/open/close blocks lower surfaces, including
        // unsupported recipes. A hidden parent menu is never an input owner.
    } else if (in_battle) {
        // A real stage4/6 setup may publish. Unknown/retired battle stages
        // block story/EVD instead of falling through to a background surface.
        if (battle_identity_.active && (battle_identity_.stage==at1_battle_pointer::Stage::command ||
            battle_identity_.stage==at1_battle_pointer::Stage::target))
            next=Owner::battle;
    } else {
        const auto choice=choice_.binding();
        if (choice.generation && choice.group>=0 && range(ram,choice.descriptor,1111) &&
            ram[choice.descriptor+1110]==1) next=Owner::choice;
        else {
            constexpr auto b=at1_dialogue_pointer::base;
            const auto index=u16(ram,b+2400);
            if (index<5 && range(ram,b,2420) && u16(ram,b+2402)==0 &&
                ram[b+2410]==1 && ram[b+2415]==0) {
                slot=b+index*at1_dialogue_pointer::stride;
                generation=dialogue_.native_generation(slot);
                if (generation && u16(ram,slot)!=0xffff && ram[slot+18]==0 &&
                    ram[slot+19]==0 && u16(ram,slot+28)==100) next=Owner::dialogue;
            }
        }
    }
    handoff(next);
    auto shop=shop_binding(ram);if(!shop.active)shop=shop_quantity_binding(ram);if(!shop.active)shop=shop_confirmation_binding(ram);
    if(shop!=shop_identity_) {revoke();serial(epoch_);shop_identity_=shop;}
    shop_.bind(shop);
    if(next==Owner::music_hall && music_navigation_.generation) {
        if(music_navigation_==music && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {music_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::grathnode && grathnode_navigation_.source.generation) {
        if(grathnode_navigation_==grathnode && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {grathnode_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::reyvateil && reyvateil_navigation_.source.generation) {
        if(reyvateil_navigation_==reyvateil && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {reyvateil_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::gallery && gallery_navigation_.source.generation) {
        if(gallery_navigation_==gallery && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {gallery_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::movie_theater && movie_navigation_.generation) {
        if(movie_navigation_==movie && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {movie_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::title_extra && extra_navigation_.generation) {
        if(extra_navigation_==extra && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {extra_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::title && title_navigation_.generation) {
        if(title_navigation_==title && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {title_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::save_slots && save_navigation_.generation) {
        if(save_navigation_==save && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {save_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::main_menu && main_navigation_.generation) {
        const auto env=transport_.environment();
        if(main_navigation_==main_menu_binding() && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {main_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::choice && choice_navigation_.generation) {
        const auto env=transport_.environment();
        if(choice_navigation_==choice_.binding() && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {choice_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if((next==Owner::items||next==Owner::items_confirmation||next==Owner::items_target) && items_navigation_.generation) {
        const auto env=transport_.environment();
        if(items_navigation_==items_.binding() && (items_.active(ram)||at1_items_categories::active(ram,items_.binding())||at1_items_confirmation::active(ram,items_.binding())||at1_items_target::active(ram,item_target_.binding())) && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {items_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::recipe && recipe_navigation_.generation) {
        const auto env=transport_.environment();
        if(recipe_navigation_==recipe_.binding() && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {recipe_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if(next==Owner::battle && battle_navigation_.generation) {
        const auto env=transport_.environment();
        if(battle_navigation_==battle_identity_ && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {battle_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if((native_menu_spec(next)!=nullptr) && equipment_navigation_.generation) {
        const auto env=transport_.environment();
        if(equipment_navigation_==equipment && desktop_input::keyboard_navigation().active(frame_,env))
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        else {equipment_navigation_={};desktop_input::keyboard_navigation().revoke();}
    }
    if (next==Owner::dialogue) {
        if (slot!=dialogue_slot_ || generation!=dialogue_generation_) {
            revoke(); serial(epoch_);
            dialogue_slot_=slot; dialogue_generation_=generation;
        }
        dialogue_.set_context({slot,generation,epoch_,viewport_,true});
    } else dialogue_.set_context({});
}
void Coordinator::flush(std::span<const std::uint8_t> ram) {
    std::array<Submitted,3> ready{};
    {
        std::lock_guard lock(mutex_);
        unsigned n=0;
        for (auto &s:submitted_) if (s.acknowledged) { ready[n++]=s; s={}; }
    }
    std::sort(ready.begin(),ready.end(),[](const auto &a,const auto &b){return a.frame<b.frame;});
    for (const auto &s:ready) {
        if (!s.frame || s.epoch!=epoch_ || s.owner!=owner_) continue;
        if (!s.success || !s.valid || frame_<s.frame || frame_-s.frame>2) { revoke(); continue; }
        // Source keyboard ownership does not depend on a coordinate transform.
        // Pointer admission does: movie/mixed fallback may use another aspect.
        if (!s.viewport_matches && owner_!=Owner::main_menu &&
            owner_!=Owner::items_target && owner_!=Owner::items_confirmation && owner_!=Owner::recipe && owner_!=Owner::items && owner_!=Owner::battle && owner_!=Owner::save_slots && owner_!=Owner::title && owner_!=Owner::title_extra && owner_!=Owner::music_hall && owner_!=Owner::movie_theater && owner_!=Owner::gallery && owner_!=Owner::grathnode && owner_!=Owner::reyvateil && native_menu_spec(owner_)==nullptr) { revoke(); continue; }
        if (!s.viewport_matches) {
            main_cancel_pending_=false;main_cancel_image_={};
            transport_.clear();menu_.cancel();recipe_.cancel();items_.cancel();items_pending_=false;battle_.cancel();
            recipe_pending_=battle_pending_=false;
            battle_acked_={};battle_ack_slot_=0;
        }
        if(owner_==Owner::music_hall) {
            if(!(s.music==music_binding(ram)))continue;
            transport_.clear();music_navigation_=s.music;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::grathnode) {
            if(!(s.grathnode==grathnode_binding(ram)))continue;
            transport_.clear();grathnode_navigation_=s.grathnode;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::reyvateil) {
            if(!(s.reyvateil==reyvateil_binding(ram)))continue;
            transport_.clear();reyvateil_navigation_=s.reyvateil;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::gallery) {
            if(!(s.gallery==gallery_binding(ram)))continue;
            transport_.clear();gallery_navigation_=s.gallery;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::movie_theater) {
            if(!(s.movie==movie_binding(ram)))continue;
            transport_.clear();movie_navigation_=s.movie;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::title_extra) {
            if(!(s.extra==extra_binding(ram)))continue;
            transport_.clear();extra_navigation_=s.extra;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::title) {
            if(!(s.title==title_binding(ram)))continue;
            transport_.clear();title_navigation_=s.title;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::save_slots) {
            if(!(s.save==save_binding(ram)))continue;
            transport_.clear();save_navigation_=s.save;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::pc_page) {
            if(pc_presented_generation_!=s.pc.generation) {
                if(!serial(menu_surface_))return;
            }
            if(!at1_system_menu::pointer_present(s.pc,menu_surface_)){revoke();continue;}
            pc_presented_generation_=s.pc.generation;
            desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,!s.pc.root,
                !s.pc.root || std::any_of(s.pc.original.begin(),s.pc.original.end(),[](const auto &t){return t.shown;})};
            if(s.pc.root)for(unsigned i=0;i<2;++i)if(s.pc.original[18+i].shown) {
                const auto &r=s.pc.original[18+i].bounds16;
                surface.drag_owner=epoch_;
                surface.drag_regions[i]={4+i,{
                    int((std::int64_t(r[0])*65536+640*16-1)/(640*16)),
                    int((std::int64_t(r[1])*65536+448*16-1)/(448*16)),
                    int(std::int64_t(r[2])*65536/(640*16)),
                    int(std::int64_t(r[3])*65536/(448*16))}};
            }
            transport_.publish(surface);
        } else if (native_menu_spec(owner_)!=nullptr) {
            if (!(s.equipment==keyboard_menu_binding(ram))) continue;
            if(owner_==Owner::shop) {
                const bool confirmation=s.shop_confirmation_valid && !widescreen_ && s.viewport_matches && s.shop_confirmation.binding==shop_confirmation_binding(ram) && at1_shop_pointer::confirmation_matches(ram,s.shop_confirmation,s.shop_confirmation.selected);
                if(confirmation!=shop_confirm_presented_valid_ || (confirmation&&!at1_shop_pointer::same_confirmation(shop_confirm_presented_,s.shop_confirmation))){
                    transport_.clear();shop_confirm_pending_=-1;if(!serial(menu_surface_))return;
                }
                shop_confirm_presented_=s.shop_confirmation;shop_confirm_presented_valid_=confirmation;
                const bool quantity=s.quantity_valid && !widescreen_ && s.viewport_matches && s.quantity.binding==shop_quantity_binding(ram) && at1_shop_pointer::quantity_matches(ram,s.quantity);
                if(quantity!=quantity_presented_valid_ || (quantity&&!at1_shop_pointer::same_quantity(quantity_presented_,s.quantity))) {
                    transport_.clear();quantity_operand_=0;if(!serial(menu_surface_))return;
                }
                quantity_presented_=s.quantity;quantity_presented_valid_=quantity;
                const bool pointer=s.shop_valid && !widescreen_ && s.viewport_matches && s.shop.binding==shop_binding(ram) && shop_.active(ram);
                if(pointer!=shop_presented_valid_ || (pointer&&!at1_shop_pointer::same_surface(shop_presented_,s.shop))) {
                    transport_.clear();shop_.cancel();shop_pending_=false;if(!serial(menu_surface_))return;
                }
                shop_presented_=s.shop;shop_presented_valid_=pointer;
                if(pointer||quantity||confirmation)transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true,true});
                else transport_.clear();
            } else transport_.clear(); // other source-owned native menus remain keyboard-only
            equipment_navigation_=s.equipment;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::battle) {
            if (!(s.battle.binding==battle_identity_) || consumed_battle_==s.battle.binding.generation) continue;
            if (!battle_presented_valid_ || !at1_battle_pointer::same_identity_surface(battle_presented_,s.battle)) {
                transport_.clear(); battle_.cancel(); battle_pending_=false;
                battle_acked_={}; battle_ack_slot_=0;
                if (!serial(menu_surface_)) return;
            }
            battle_presented_=s.battle; battle_presented_valid_=s.viewport_matches;
            battle_acked_[battle_ack_slot_]=s.battle;
            battle_ack_slot_=(battle_ack_slot_+1)%battle_acked_.size();
            if (!widescreen_ && s.viewport_matches) transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,s.battle.binding.stage==at1_battle_pointer::Stage::target,true});
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            battle_navigation_=s.battle.binding;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::items_target) {
            if(s.item_target.binding!=item_target_.binding()||!at1_items_target::active(ram,item_target_.binding()))continue;
            const bool pointer=s.viewport_matches&&(!widescreen_||s.target_packet_proven);
            if(pointer!=item_target_presented_valid_||(pointer&&!at1_items_target::same_surface(item_target_presented_,s.item_target))){
                transport_.clear();item_target_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_target_presented_=s.item_target;item_target_presented_valid_=pointer;
            if(pointer)transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if(owner_==Owner::items_confirmation) {
            if(!(s.item_confirm.binding==items_.binding())||!at1_items_confirmation::active(ram,items_.binding()))continue;
            const bool pointer=s.viewport_matches&&!widescreen_;
            if(pointer!=item_confirm_presented_valid_ || (pointer&&!at1_items_confirmation::same_surface(item_confirm_presented_,s.item_confirm))) {
                transport_.clear();item_confirm_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_confirm_presented_=s.item_confirm;item_confirm_presented_valid_=pointer;
            if(pointer)transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::items) {
            const auto binding=items_.binding();
            if (((s.items_list_valid||s.items_empty_valid) && !(s.items.binding==binding)) ||
                (s.items_tabs_valid && !(s.item_tabs.binding==binding))) continue;
            const bool lists=(s.items_list_valid&&items_.active(ram))||(s.items_empty_valid&&items_.empty_active(ram));
            const bool tabs=s.items_tabs_valid&&at1_items_categories::active(ram,binding);
            if(!lists&&!tabs)continue;
            // An empty list has no row hit geometry. Its cancel-only surface is
            // backed by the completed category draw, not a fabricated list row.
            const bool empty=s.items_empty_valid&&tabs;
            const bool list_pointer=lists && (!s.items_empty_valid||tabs) && s.viewport_matches && (!widescreen_ || (empty?s.category_packet_proven:s.list_packet_proven));
            const bool tab_pointer=tabs && s.viewport_matches && (!widescreen_ || s.category_packet_proven);
            if (list_pointer!=items_presented_valid_ || tab_pointer!=item_tabs_presented_valid_ ||
                (list_pointer&&!at1_items_pointer::same_surface(items_presented_,s.items)) ||
                (tab_pointer&&!at1_items_categories::same_surface(item_tabs_presented_,s.item_tabs))) {
                transport_.clear(); items_.cancel(); items_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            items_presented_=s.items; items_presented_valid_=list_pointer;
            item_tabs_presented_=s.item_tabs;item_tabs_presented_valid_=tab_pointer;
            if(items_presented_valid_||item_tabs_presented_valid_) transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,items_presented_valid_,true});
            else transport_.clear(); // keyboard uses source ACK, never guessed wide coordinates
            items_navigation_=binding;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::recipe) {
            if (!(s.recipe.binding==recipe_.binding()) || consumed_recipe_==s.recipe.binding.generation) continue;
            if (!recipe_presented_valid_ || !at1_recipe_pointer::same_surface(recipe_presented_,s.recipe) || (widescreen_ && !s.list_packet_proven)) {
                transport_.clear(); recipe_.cancel(); recipe_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            recipe_presented_=s.recipe; recipe_presented_valid_=s.viewport_matches && (!widescreen_ || s.list_packet_proven);
            if (recipe_presented_valid_) transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,(s.recipe.selector_flags&0x400)!=0,true});
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            recipe_navigation_=s.recipe.binding;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::choice) {
            if (!(s.choice.binding==choice_.binding()) || consumed_choice_==s.choice.binding.generation) continue;
            // Runtime supplies only native lifetime. Its old same-clock queue is
            // not submitted: all consumers share THIS producer-token mailbox.
            if (!choice_presented_valid_ || !same_choice(choice_presented_,s.choice)) {
                transport_.clear();
                if (!serial(menu_surface_)) return;
            }
            choice_presented_=s.choice; choice_presented_valid_=true;
            transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,false});
            choice_navigation_=s.choice.binding;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        } else if (owner_==Owner::dialogue) {
            dialogue_.publish_presented(ram,s.dialogue,frame_);
        } else if (owner_==Owner::main_menu) {
            if (!(s.menu.binding==main_menu_binding()) || consumed_menu_==s.menu.binding.generation) continue;
            if (!presented_valid_ || !same_menu(presented_,s.menu)) {
                main_cancel_pending_=false;main_cancel_image_={};
                transport_.clear();
                if (!serial(menu_surface_)) return;
            }
            presented_=s.menu; presented_valid_=s.viewport_matches;
            if (s.viewport_matches) transport_.publish({desktop_input::SurfaceKind::menu,menu_surface_,s.frame,false,(s.menu.selector_flags&0x400)!=0});
            else transport_.clear();
            main_navigation_=s.menu.binding;
            desktop_input::keyboard_navigation().publish(frame_,viewport_);
        }
    }
}
void Coordinator::frame_boundary(std::span<const std::uint8_t> ram) { refresh(ram); flush(ram); }
void Coordinator::menu_lifetime(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    const auto site=std::find_if(std::begin(menu_words),std::end(menu_words),[pc](const auto &w){return w[0]==pc;});
    if (site==std::end(menu_words)) return;
    if (u32(ram,pc)!=(*site)[1]) { cancel(); return; }
    const auto sp=c.r[29].w[0];
    if (pc==0x2bf4ec) {
        if (menu_depth_==menus_.size() || sp<44848 || !range(ram,sp-44848,44848)) { cancel(); return; }
        if (menu_depth_) menus_[menu_depth_-1].binding.active=false;
        handoff(Owner::none);
        menus_[menu_depth_++]={sp-44848,{}};
        return;
    }
    if (!menu_depth_) return; // never adopt a builder/resume without real entry
    auto &top=menus_[menu_depth_-1];
    if (pc==0x2bf064) {
        const auto mode=c.r[5].w[0];
        if (c.r[4].w[0]!=top.stack || sp!=top.stack || c.r[31].w[0]!=0x2bf544 || mode>2) {
            top.binding={}; handoff(Owner::none); return;
        }
        if (serial(menu_serial_)) top.binding={top.stack,menu_serial_,int(mode),at1_crafting_pointer::Consumer::main_menu,false};
    } else if (sp==top.stack) {
        if (pc==0x2bf544 && top.binding.generation) top.binding.active=true;
        if (pc==0x2bf5dc && top.binding.generation && c.r[18].w[0]==top.stack) {
            if (serial(menu_serial_)) { top.binding.generation=menu_serial_; top.binding.active=true; }
        }
        if (pc==0x2bf6ac || (pc==0x2bf5b0 && (c.r[2].w[0]==1 || c.r[2].w[0]==2))) {
            top.binding.active=false; handoff(Owner::none);
        }
        if (pc==0x2bf6cc) {
            top={}; --menu_depth_; handoff(Owner::none);
        }
    }
}
void Coordinator::before_instruction(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if (!enabled_) return;
    if(pc==0x2bec78||pc==0x2bec40){items_observe(c,pc,ram);return;}
    if(pc==0x2bee10)items_observe(c,pc,ram);
    menu_lifetime(c,pc,ram);
    if (pc!=0x2bee10) choice_.before_instruction(c,pc,ram);
    frame_boundary(ram);
    if (pc==0x2bee10 && owner_==Owner::choice) {
        choice_collected_valid_=choice_bridge_.capture(ram,choice_.binding(),
            {pc,c.r[16].w[0],c.r[29].w[0],collection_token_},{0,0,65536,65536,viewport_},choice_collected_);
    }
    if (pc==0x2bee10 && owner_==Owner::main_menu) {
        collected_valid_=menu_.capture(ram,main_menu_binding(),{pc,c.r[16].w[0],c.r[29].w[0],collection_token_},
                                      // Same source-bound cap/fill/text affine, in normalized fitted-viewport units.
                                      {widescreen_?8192.0:0.0,0,widescreen_?49152.0:65536.0,65536,viewport_},collected_);
    }
}
void Coordinator::battle_observe(Cpu &c, at1_battle_pointer::Seam seam, std::span<const std::uint8_t> ram) {
    namespace bp=at1_battle_pointer;
    using bp::Seam;
    if (!enabled_) return;
    constexpr std::uint32_t sites[][2]={
        {0x1d04c8,0x27bdffa0},{0x1d0698,0xdfb00010},{0x1d07f0,0x0260102d},
        {0x2ba528,0x27bdff90},{0x2ba8b8,0xdfb10028},{0x2ba288,0x27bdfd80},
        {0x12d134,0xdfb00010},{0x2ba510,0xdfb00000},{0x2b9df4,0x0c047a0c},
        {0x1d12e4,0x27bdffd0},{0x1d15c8,0xdfb00000},
        {0x1d149c,0xdfb00000},{0x1ced54,0x27bdff40},{0x1cf648,0xdfb00070},
        {0x1d573c,0x27bdffa0},{0x1db800,0x27bdffe0},{0x128728,0x25ce0001},
        {0x1e2704,0x27bdfff0},{0x1d5104,0x27bdfff0},{0x2b9da8,0xde0f0430}};
    const auto index=static_cast<unsigned>(seam), sp=c.r[29].w[0];
    if (index>=std::size(sites) || u32(ram,sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::body_drawn) {
        static const bool trace_art=std::getenv("PS2_AT1_ART_TRACE")!=nullptr;
        if(trace_art)art_trace_body(c,ram,ps2::frame_count(),{PS2_SPR,kScratchpadSize});
    }
    if (seam==Seam::command_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        // Actual stage4 dispatcher -> setup, before the 96-byte prologue.
        // Entry token is consumed by ready; an address/settled bytes are no birth.
        if (range(ram,b,0x1b2ba0) && !(b&15) && u32(ram,0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==4 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=96 && range(ram,sp-96,144) && u32(ram,sp+40)==0x1e1214) {
            battle_setup_sp_=sp-96; battle_setup_owner_=b;
        }
    } else if (seam==Seam::command_ready) {
        const auto b=c.r[19].w[0], a=c.r[18].w[0];
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            range(ram,b,0x1b2ba0) && u32(ram,0x863dd0)==b &&
            u32(ram,sp+88)==0x1cf830 && u32(ram,sp+136)==0x1e1214 &&
            a>=b+0xdfee0 && (a-b-0xdfee0)%35904==0 && (a-b-0xdfee0)/35904<23 &&
            range(ram,a,35904) && ram[a+35817] && u32(ram,a+32)==0 &&
            u32(ram,a+36)==u32(ram,b+0xcd224);
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={};
        if (ready && serial(battle_serial_)) {
            battle_identity_={b,a,battle_serial_,bp::Stage::command,true};
            battle_turn_=u32(ram,a+36);
        }
    } else if (seam==Seam::command_return) {
        // End of EVERY evaluation (-1 included). Only a real setup can rearm
        // after a non-loop return; native cancel remains the original consumer.
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[18].w[0]!=battle_identity_.owner ||
            u32(ram,sp+32)!=0x1cf874 || c.r[19].sw[0]!=-1)) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
        }
    } else if (seam==Seam::target_enter) {
        revoke(); owner_=Owner::none; serial(epoch_);
        battle_identity_={}; battle_setup_sp_=battle_setup_owner_=0;
        const auto b=c.r[4].w[0];
        if (range(ram,b,0x1b2ba0) && !(b&15) && u32(ram,0x863dd0)==b &&
            c.r[16].w[0]==b && c.r[17].w[0]==6 && c.r[31].w[0]==0x1cf830 &&
            !(sp&15) && sp>=48 && range(ram,sp-48,96) && u32(ram,sp+40)==0x1d12d8) {
            battle_setup_sp_=sp-48; battle_setup_owner_=b;
        }
    } else if (seam==Seam::target_ready) {
        const auto b=c.r[18].w[0]; unsigned actor=0;
        const bool ready=battle_setup_sp_ && sp==battle_setup_sp_ && b==battle_setup_owner_ &&
            range(ram,b,0x1b2ba0) && u32(ram,0x863dd0)==b &&
            u32(ram,sp+40)==0x1cf830 && u32(ram,sp+88)==0x1d12d8;
        if (ready) for (unsigned slot=0;slot<23;++slot) {
            const auto a=b+0xdfee0+slot*35904;
            if (ram[a+35817] && u32(ram,a+32)==0 && u32(ram,a+36)==u32(ram,b+0xcd224)) {
                if (actor) { actor=0; break; } actor=a;
            }
        }
        battle_setup_sp_=battle_setup_owner_=0;
        revoke(); owner_=Owner::none; serial(epoch_); battle_identity_={};
        if (actor && serial(battle_serial_)) {
            battle_identity_={b,actor,battle_serial_,bp::Stage::target,true};
            battle_turn_=u32(ram,actor+36);
        }
    } else if (seam==Seam::target_return) {
        battle_.cancel(); battle_pending_=false;
        if (battle_identity_.active && (c.r[20].w[0]!=battle_identity_.owner ||
            u32(ram,sp+40)!=0x1cf874 || c.r[2].sw[0]!=-1)) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
        }
    } else if (seam==Seam::actor_reset) {
        const auto b=battle_identity_.owner, actor=c.r[4].w[0];
        if (b && actor>=b+0xdfee0 && (actor-b-0xdfee0)%35904==0 &&
            (actor-b-0xdfee0)/35904<23) {
            revoke(); battle_identity_.active=false; battle_identity_.stage=bp::Stage::unsupported;
            battle_setup_sp_=battle_setup_owner_=0;
        }
    }
    frame_boundary(ram);
    if (owner_!=Owner::battle) return;
    const auto b=battle_identity_; const auto w=b.owner+bp::ring_offset;
    if (seam==Seam::target_draw_begin && b.stage==bp::Stage::target) {
        battle_collected_valid_=false;
        if (c.r[4].w[0]==b.owner) battle_.begin_draw(ram,b,collection_token_,{0,0,65536,65536,viewport_});
        else battle_.reset();
    } else if (seam==Seam::target_draw_end && b.stage==bp::Stage::target) {
        if (c.r[23].w[0]==b.owner)
            battle_collected_valid_=battle_.finish_draw(ram,b,battle_collected_);
    } else if (seam==Seam::body_enter || seam==Seam::body_renderer) {
        battle_.body_enter(ram,{sites[index][0],c.r[5].w[0],sp});
    } else if (seam==Seam::body_drawn) {
        battle_.body_draw(ram,{0x128728,sp,c.r[20].w[0],c.r[12].w[0],c.r[16].w[0]},
                          {PS2_SPR,kScratchpadSize});
    } else if (seam==Seam::draw_begin && b.stage==bp::Stage::command) {
        battle_collected_valid_=false;
        if (c.r[5].w[0]==w) battle_.begin_draw(ram,b,collection_token_,{0,0,65536,65536,viewport_});
        else battle_.reset();
    } else if (seam==Seam::icon_enter) {
        battle_.icon_enter(ram,{0x2ba288,c.r[5].w[0],c.r[6].w[0],sp});
    } else if (seam==Seam::primitive_drawn) {
        battle_.primitive_draw(ram,{0x12d134,sp,c.r[16].w[0],c.r[10].w[0],c.r[13].w[0]});
    } else if (seam==Seam::label_drawn && b.stage==bp::Stage::command && c.r[17].w[0]==w && u32(ram,sp+24)==0x1cf1d0) {
        battle_.label_draw(ram,{0x2ba510,c.r[17].w[0],sp});
        // The sword precedes the label. draw_end is too early to seal, and a
        // non-Attack selected label must not erase the independently drawn sword.
        battle_collected_valid_=battle_.finish_draw(ram,b,battle_collected_);
    } else if(seam==Seam::before_ring_navigation && b.stage==bp::Stage::command) {
        battle_.cancel();battle_pending_=false;
        if(widescreen_||!battle_presented_valid_||consumed_battle_==b.generation)return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command,true))return;
        const auto image=std::find_if(battle_acked_.begin(),battle_acked_.end(),[&](const auto&s){return s.frame&&s.frame==command.presented_frame&&s.binding==b;});
        if(image==battle_acked_.end())return;
        const bp::Event event{bp::EventKind::primary_down,double(command.x),double(command.y),image->frame,viewport_};
        battle_pending_=battle_.ring_wheel_input(event,*image,b,ram,{0x2b9da8,c.r[16].w[0],sp},
            {frame_,viewport_,available_,true},command.action==desktop_input::PointerAction::increment?-1:1);
    } else if (seam==Seam::before_selector || seam==Seam::before_target_selector) {
        if(seam==Seam::before_selector&&b.stage==bp::Stage::command&&battle_pending_&&battle_.wheel_pending())return;

        battle_.cancel(); battle_pending_=false;
        if (widescreen_) return; // authenticated keyboard-only source owner
        if (!battle_presented_valid_ || consumed_battle_==b.generation) return;
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            battle_.cancel();
            if ((command.action!=desktop_input::PointerAction::activate && command.action!=desktop_input::PointerAction::cancel && command.action!=desktop_input::PointerAction::increment && command.action!=desktop_input::PointerAction::decrement) || command.x<0 || command.x>=65536 ||
                command.y<0 || command.y>=65536) continue;
            const auto found=std::find_if(battle_acked_.begin(),battle_acked_.end(),[&](const auto &s) {
                return s.frame && s.frame==command.presented_frame && s.binding==b;
            });
            if (found==battle_acked_.end()) continue; // unknown/retired image: NEVER latest fallback
            const auto image=*found;
            const bool target=b.stage==bp::Stage::target;
            if (target != (seam==Seam::before_target_selector)) continue;
            const bp::Update update{target ? 0x1e2704u : 0x2b9df4u,target ? c.r[4].w[0] : c.r[16].w[0],sp};
            const bp::Environment environment{frame_,viewport_,available_,true};
            if(command.action==desktop_input::PointerAction::increment||command.action==desktop_input::PointerAction::decrement){
                if(target && battle_.wheel_input(image,b,ram,update,environment,
                    command.action==desktop_input::PointerAction::increment?-1:1)){
                    battle_pending_=true;return;
                }
                continue;
            }
            if(command.action==desktop_input::PointerAction::cancel){
                if(target && battle_.cancel_input(image,b,ram,update,environment)){
                    battle_pending_=true;return; // original cancel operand/consumer, no setter
                }
                continue;
            }
            bp::Event event{bp::EventKind::primary_down,double(command.x),double(command.y),image.frame,viewport_};
            if (battle_.handle(event,image,b,ram,update,environment).kind!=bp::ActionKind::focus) continue;
            event.kind=bp::EventKind::primary_up;
            const auto action=battle_.handle(event,image,b,ram,update,environment);
            if (action.kind!=bp::ActionKind::confirm || action.command_id!=0) continue;
            if (target ? (action.setter_pc!=0x1e268c || action.ring!=b.owner+bp::target_offset || action.target_id<0) :
                         (action.setter_pc!=0x2baa74 || action.ring!=w)) continue;
            try {
                const bool done=target ? bp::focus_target(c,0x1e2704,action.ring,action.target_id) :
                                         kernel::set_battle_pointer_focus(c,0x2b9df4,w,action.ordinal);
                if (!done) { revoke(); return; }
            } catch (...) { revoke(); throw; } // preserve the native fatal/unwind state
            battle_pending_=true;
            return; // original command/target selector and its native consumer run next
        }
    }
}
void Coordinator::recipe_observe(Cpu &c, at1_recipe_pointer::Seam seam, std::span<const std::uint8_t> ram) {
    using at1_recipe_pointer::Seam;
    if (!enabled_) return;
    constexpr std::uint32_t sites[][2]={{0x317488,0x0c0c5caf},{0x312ec8,0x27bdffe0},
        {0x313558,0x01c0102d},{0x317490,0x0040882d},{0x142338,0x27bdffb0},
        {0x117e68,0x1000045e},{0x142704,0xdfb00000},{0x3132e8,0x000f7840}};
    const auto index=static_cast<unsigned>(seam);
    if (index>=std::size(sites) || u32(ram,sites[index][0])!=sites[index][1]) { cancel(); return; }
    if (seam==Seam::allocation_ready || seam==Seam::allocation_retire)
        recipe_.lifetime(sites[index][0],c.r[16].w[0]);
    else if (seam==Seam::recipe_enter) recipe_.lifetime(0x312ec8,c.r[4].w[0]);
    else if (seam==Seam::recipe_return) {
        recipe_.lifetime(0x313558,c.r[19].w[0],c.r[14].sw[0]);
        recipe_.cancel(); recipe_pending_=false; // end of this evaluation, even -1
    }
    frame_boundary(ram);
    if(owner_==Owner::shop) {
        if(seam==Seam::row_rendered && c.r[21].w[0]==0x417c90)shop_confirm_.row(ram,c.r[29].w[0],c.r[21].w[0]);
        const auto b=shop_binding(ram);const auto g=b.owner+2224,sp=c.r[29].w[0];
        if(!b.active)return;
        if(seam==Seam::list_begin && c.r[5].w[0]==g) {
            shop_collected_valid_=false;
            shop_.begin_draw(b,collection_token_,{0,0,65536,65536,viewport_});
        } else if(seam==Seam::list_rendered && c.r[17].w[0]==g)
            shop_collected_valid_=shop_.finish_draw(ram,{0x142704,g,sp},shop_collected_);
        return;
    }
    if(owner_==Owner::items_confirmation) {
        if(seam==Seam::row_rendered && c.r[21].w[0]==0x417c90)item_confirm_.row(ram,c.r[29].w[0],c.r[21].w[0]);
        return;
    }
    if (owner_==Owner::items) {
        const auto b=items_.binding(); const auto g=b.owner+2704, sp=c.r[29].w[0];
        if(seam==Seam::row_rendered)for(unsigned i=0;i<8;++i) {
            const auto record=0x421260+48*(i<4?3+5*i:22+3*(i-4));
            if(c.r[21].w[0]==record) {
                const bool captured=item_tabs_.row(ram,sp,record);
                const bool packet=!widescreen_ || (range(ram,sp,1728) &&
                    at1_widescreen::session().consume_category_row(u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704)));
                category_packet_proven_=category_packet_proven_ && captured && packet;
                return;
            }
        }
        if (seam==Seam::list_begin && c.r[5].w[0]==g) {
            items_collected_valid_=false;
            items_packet_proven_=false;
            if (widescreen_) at1_widescreen::session().begin_list_capture();
            items_.begin_draw(b,collection_token_,{widescreen_?8192.0:0.0,0,widescreen_?49152.0:65536.0,65536,viewport_});
        } else if (seam==Seam::row_rendered && range(ram,sp,2288) &&
                   u32(ram,sp+2216)==0x1163f4 && u32(ram,sp+2232)==g && u32(ram,sp+2256)==0x1425fc) {
            const bool captured=items_.row_draw(ram,{0x117e68,sp,c.r[21].w[0]});
            items_packet_proven_=captured && (!widescreen_ || at1_widescreen::session().consume_list_row(
                u32(ram,sp+1720),u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704),20*16));
        } else if (seam==Seam::list_rendered && c.r[17].w[0]==g) {
            items_collected_valid_=items_.finish_draw(ram,{0x142704,g,sp},items_collected_);
        }
        return;
    }
    if (owner_!=Owner::recipe) return;
    const auto b=recipe_.binding(); const auto g=b.owner+2416, sp=c.r[29].w[0];
    if (seam==Seam::list_begin && c.r[5].w[0]==g) {
        recipe_collected_valid_=false;
        recipe_packet_proven_=false;
            if (widescreen_) at1_widescreen::session().begin_list_capture();
            recipe_.begin_draw(b,collection_token_,{widescreen_?8192.0:0.0,0,widescreen_?49152.0:65536.0,65536,viewport_});
    } else if (seam==Seam::row_rendered && range(ram,sp,2288) &&
               u32(ram,sp+2216)==0x1163f4 && u32(ram,sp+2232)==g && u32(ram,sp+2256)==0x1425fc) {
        const bool captured=recipe_.row_draw(ram,{0x117e68,sp,c.r[21].w[0]});
            recipe_packet_proven_=captured && (!widescreen_ || at1_widescreen::session().consume_list_row(
                u32(ram,sp+1720),u32(ram,sp+1696),u32(ram,sp+1700),u32(ram,sp+1704),20*16));
    } else if (seam==Seam::list_rendered && c.r[17].w[0]==g) {
        recipe_collected_valid_=recipe_.finish_draw(ram,{0x142704,g,sp},recipe_collected_);
    } else if (seam==Seam::before_mapping) {
        // A pending pulse belongs to ONE update evaluation, not the next frame.
        recipe_.cancel(); recipe_pending_=false;
        if (consumed_recipe_==b.generation || c.r[19].w[0]!=b.owner) { revoke(); return; }
        if (!recipe_presented_valid_ || frame_<recipe_presented_.frame ||
            frame_-recipe_presented_.frame>2 || u32(ram,0xadea30) || u32(ram,0xadea28)) {
            // Native pad/keyboard wins this evaluation. Retire pointer geometry
            // and queued clicks, not the authenticated keyboard source lifetime.
            recipe_presented_valid_=false;transport_.clear();return;
        }
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            if(command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement) {
                const auto action=recipe_.scroll({at1_pointer::EventKind::move,double(command.x),double(command.y),recipe_presented_.frame,viewport_},
                    command.action==desktop_input::PointerAction::increment?-1:1,recipe_presented_,b,ram,{0x3132e8,b.owner});
                if(action.kind!=at1_pointer::ActionKind::focus)continue;
                if(!kernel::scroll_recipe_pointer_focus(c,0x3132e8,b.owner,action.ordinal,action.recipe_id)){revoke();return;}
                // The original clamp may shift rows. Require a fresh ACK before
                // another pointer command, and never turn a wheel into crafting.
                recipe_.cancel();recipe_presented_valid_=false;transport_.clear();return;
            }
            if(command.action==desktop_input::PointerAction::cancel) {
                // Exact source getter continuation and original 48-byte stage frame.
                if(c.r[17].w[0]!=b.owner+0x28000 || c.r[28].w[0]!=0xa7ea70 ||
                   (c.r[31].w[0]!=0x313154&&c.r[31].w[0]!=0x3132e4) || (sp&15) ||
                   sp<0xd27c90 || !range(ram,sp-32,80) ||
                   (sp-32<b.owner+0x2f630&&b.owner<sp+48) || u32(ram,sp+40)!=0x13cd18 ||
                   c.r[15].sd[0]!=recipe_presented_.selected)continue;
                if(recipe_.cancel_input({at1_pointer::EventKind::cancel,0,0,recipe_presented_.frame,viewport_},recipe_presented_,b,ram,{0x3132e8,b.owner})) {
                    recipe_pending_=true;recipe_update_sp_=sp;transport_.clear();return;
                }
                continue;
            }
            if (command.action!=desktop_input::PointerAction::activate || command.x<0 || command.x>=65536 ||
                command.y<0 || command.y>=65536) { recipe_.cancel(); continue; }
            at1_pointer::Event e{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),recipe_presented_.frame,viewport_};
            if (recipe_.handle(e,recipe_presented_,b,ram,{0x3132e8,b.owner}).kind!=at1_pointer::ActionKind::focus) continue;
            e.kind=at1_pointer::EventKind::primary_up;
            const auto action=recipe_.handle(e,recipe_presented_,b,ram,{0x3132e8,b.owner});
            if (action.kind!=at1_pointer::ActionKind::confirm) continue;
            if (!kernel::set_recipe_pointer_focus(c,0x3132e8,b.owner,action.ordinal,action.recipe_id)) { revoke(); return; }
            recipe_pending_=true; recipe_update_sp_=sp;
            return; // original 3132e8 mapping runs next, never manufactured here
        }
    }
}
void Coordinator::items_target_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(pc==0x11715c && enabled_) {
        if(!range(ram,pc,4)||u32(ram,pc)!=0x100007a1){cancel();return;}
        frame_boundary(ram);
        if(owner_==Owner::shop) {
            const auto record=c.r[21].w[0];
            if(record==0x4284c0)quantity_.row(ram,c.r[29].w[0],record);
            if(record>=0x429510+72*48 && record<0x429510+77*48)
                shop_.row_draw(ram,{pc,c.r[29].w[0],record});
            return;
        }
    }
    if(!enabled_)return;
    const auto sp=c.r[29].w[0];
    if(pc==0x3285d8||pc==0x328628){
        if(u32(ram,pc)!=(pc==0x3285d8?0x00108400u:0x340cd6c0u)){cancel();return;}
        const auto parent=items_.binding();
        const bool intended=parent.active&&std::uint64_t(sp)+55072==parent.owner;
        if(!item_target_.lifetime(ram,parent,pc,sp)&&intended){cancel();return;}
    }
    frame_boundary(ram);
    if(owner_!=Owner::items_target)return;
    const auto b=item_target_.binding();
    if(pc==0x2c22a4){
        if(u32(ram,pc)!=0x27bdffe0){cancel();return;}
        item_target_collected_valid_=false;target_packet_proven_=false;
        const bool began=item_target_.begin(ram,collection_token_,{widescreen_?8192.0:0.0,0,widescreen_?49152.0:65536.0,65536,viewport_},c.r[5].w[0],c.r[31].w[0]);
        if(widescreen_)at1_widescreen::session().begin_party_capture(began?c.r[5].w[0]:0);return;
    }
    if(pc==0x11715c){
        if(u32(ram,pc)!=0x100007a1){cancel();return;}
        const auto descriptor=c.r[21].w[0],base=b.owner+1584+16+212;
        if(descriptor>=base&&(descriptor-base)%5360==0&&(descriptor-base)/5360<8){
            const bool captured=item_target_.row(ram,sp,descriptor);
            if(widescreen_){const auto p=sp+416;
                if(captured)at1_widescreen::session().consume_party_frame(descriptor-212,u32(ram,p+4),u32(ram,p+8),u32(ram,p+12),u32(ram,p+16));
                else at1_widescreen::session().begin_party_capture(0);
            }
        }
        return;
    }
    if(pc==0x2c1014){
        if(u32(ram,pc)!=0x0c044e2d){cancel();return;}
        if(widescreen_)at1_widescreen::session().seal_party_card(c);return;
    }
    if(pc==0x2c22d4){
        if(u32(ram,pc)!=0xdfb00000){cancel();return;}
        item_target_collected_valid_=item_target_.finish(ram,sp,c.r[16].w[0],item_target_collected_);
        if(widescreen_){unsigned visible=0;if(item_target_collected_valid_)for(unsigned i=0;i<8;++i)if(item_target_collected_.cards[i].visible&&item_target_collected_.cards[i].actor>=0)visible|=1u<<i;
            target_packet_proven_=at1_widescreen::session().consume_party_grid(c.r[16].w[0],visible);
        }return;
    }
    if(pc!=0x2c20cc)return;
    if(u32(ram,pc)!=0x27bdffe0){cancel();return;}
    if(u32(ram,0xadea30)||u32(ram,0xadea28)) {
        item_target_pending_=-1;transport_.clear();return;
    }
    if(item_target_pending_!=-1){if(frame_<item_target_presented_.frame||frame_-item_target_presented_.frame>2)revoke();return;}
    if(!item_target_presented_valid_||frame_<item_target_presented_.frame||frame_-item_target_presented_.frame>2)return;
    desktop_input::PointerCommand command{};
    if(!transport_.take(frame_,menu_surface_,command))return;
    if(command.action==desktop_input::PointerAction::cancel){
        if((item_target_presented_.flags&0x400)&&c.r[4].w[0]==b.owner+1584&&c.r[16].w[0]==b.owner+1584&&c.r[17].w[0]==b.owner&&
           c.r[31].w[0]==(item_target_presented_.phase==1?0x328414u:0x328070u)&&std::uint64_t(sp)+80==b.owner&&range(ram,sp,80)&&
           u32(ram,sp+16)==0x13cd18&&u32(ram,sp+64)==0x328620&&
           at1_items_target::matches_after_focus(ram,item_target_presented_,item_target_presented_.selected))item_target_pending_=-2;
        return;
    }
    if(command.action!=desktop_input::PointerAction::activate)return;
    const auto target=item_target_.hit(ram,item_target_presented_,command.x,command.y,viewport_);
    if(target<0)return;
    if(item_target_presented_.phase==1){
        // All-highlight mode has no per-actor focus change. Admit only the exact
        // original stage-1 input call; the original selector still consumes it.
        if(c.r[4].w[0]!=b.owner+1584||c.r[16].w[0]!=b.owner+1584||c.r[17].w[0]!=b.owner||
           c.r[31].w[0]!=0x328414||std::uint64_t(sp)+80!=b.owner||
           u32(ram,sp+16)!=0x13cd18||u32(ram,sp+64)!=0x328620||
           !at1_items_target::matches_after_focus(ram,item_target_presented_,target)){revoke();return;}
    }else if(!kernel::select_items_target(c,b.owner,b.parent.owner,target)){revoke();return;}
    item_target_pending_=target;
}
void Coordinator::shop_quantity_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    const unsigned word=pc==0x30944c?0x27bdffe0u:pc==0x309578?0x0c044e2du:pc==0x11f7e4?0x27bdfff0u:pc==0x11fa74?0xdfbf0008u:0;
    if(!word||!range(ram,pc,4)||u32(ram,pc)!=word){cancel();return;}
    frame_boundary(ram);const auto sp=c.r[29].w[0];
    if(pc==0x11fa74){if(sp==quantity_stack_){quantity_operand_=quantity_stack_=0;}return;}
    const auto b=shop_quantity_binding(ram);if(!b.active)return;
    if(pc==0x30944c){
        quantity_collected_valid_=false;
        quantity_.begin(ram,b,collection_token_,{0,0,65536,65536,viewport_},c.r[5].w[0],c.r[31].w[0]);return;
    }
    if(pc==0x309578){
        quantity_collected_valid_=quantity_.finish(ram,sp,c.r[17].w[0],quantity_collected_);return;
    }
    // PRE original numeric control. Its caller is the active Shop widget, not
    // another invocation of the shared numeric selector in a hidden menu.
    quantity_operand_=quantity_stack_=0;
    if(c.r[4].w[0]!=b.owner+73408||c.r[31].w[0]!=0x309400||std::uint64_t(sp)+96!=b.stack||
       !range(ram,sp,48)||u32(ram,sp+16)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||u32(ram,sp+40)!=0x13cd18)return;
    if(!quantity_presented_valid_||frame_<quantity_presented_.frame||frame_-quantity_presented_.frame>2||
       u32(ram,0xadea30)||u32(ram,0xadea28)){transport_.clear();return;}
    desktop_input::PointerCommand command{};if(!transport_.take(frame_,menu_surface_,command))return;
    const int action=command.action==desktop_input::PointerAction::increment?1:command.action==desktop_input::PointerAction::decrement?-1:0;
    if(!action&&command.action!=desktop_input::PointerAction::activate&&command.action!=desktop_input::PointerAction::cancel)return;
    const auto direction=command.action==desktop_input::PointerAction::cancel ?
        (at1_shop_pointer::quantity_matches(ram,quantity_presented_)&&(u32(ram,b.owner+73408)&16)?0x4000u:0u):
        quantity_.direction(ram,quantity_presented_,command.x,command.y,action,viewport_);
    if(!direction)return;
    quantity_pending_=quantity_presented_;quantity_operand_=direction;quantity_stack_=sp-16;
    quantity_presented_valid_=false;transport_.clear();
}
std::uint32_t Coordinator::shop_quantity_pressed(Cpu&c,std::span<const std::uint8_t> ram,std::uint32_t original){
    if(!quantity_operand_)return original;
    frame_boundary(ram);const auto b=shop_quantity_binding(ram);const auto sp=c.r[29].w[0];
    if(original||u32(ram,0xadea30)||u32(ram,0xadea28)||!b.active||b!=quantity_pending_.binding||
       sp!=quantity_stack_||c.r[16].w[0]!=b.owner+73408||!range(ram,sp,64)||
       u32(ram,sp+8)!=0x309400||u32(ram,sp+32)!=(b.phase==6?0x2dc608u:0x2dcfbcu)||u32(ram,sp+56)!=0x13cd18||
       frame_<quantity_pending_.frame||frame_-quantity_pending_.frame>2||!at1_shop_pointer::quantity_matches(ram,quantity_pending_)){
        quantity_operand_=quantity_stack_=0;return original;
    }
    return quantity_operand_; // operand only; the original pad word is untouched
}
void Coordinator::shop_observe(Cpu &c,std::uint32_t pc,std::span<const std::uint8_t> ram) {
    if(!enabled_)return;
    if((pc!=0x2dc1f0 && pc!=0x2dcc9c)||!range(ram,pc,4)||u32(ram,pc)!=0x27bdfff0){cancel();return;}
    frame_boundary(ram);if(owner_!=Owner::shop)return;
    const auto b=shop_binding(ram);
    if(!b.active || !shop_.active(ram)){shop_.cancel();shop_pending_=false;return;}
    if(shop_pending_) {
        if(frame_>=shop_pending_frame_ && frame_-shop_pending_frame_<=2)return;
        revoke();return;
    }
    if(!shop_presented_valid_ || frame_<shop_presented_.frame || frame_-shop_presented_.frame>2 ||
       u32(ram,0xadea30)||u32(ram,0xadea28)){shop_.cancel();transport_.clear();return;}
    desktop_input::PointerCommand command{};
    for(unsigned n=0;n<16 && transport_.take(frame_,menu_surface_,command);++n) {
        const at1_shop_pointer::Update update{pc,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]};
        at1_pointer::Event e{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),shop_presented_.frame,viewport_};
        if(command.action==desktop_input::PointerAction::cancel){
            if(shop_.cancel_input(e,shop_presented_,b,ram,update)){shop_pending_=true;shop_pending_frame_=frame_;}
            return;
        }
        const bool scrolling=command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement;
        at1_shop_pointer::Action action{};
        if(scrolling)action=shop_.scroll(e,command.action==desktop_input::PointerAction::increment?-1:1,shop_presented_,b,ram,update);
        else {
            if(command.action!=desktop_input::PointerAction::activate) {shop_.cancel();continue;}
            if(shop_.handle(e,shop_presented_,b,ram,update).kind!=at1_pointer::ActionKind::focus)continue;
            e.kind=at1_pointer::EventKind::primary_up;action=shop_.handle(e,shop_presented_,b,ram,update);
            if(action.kind!=at1_pointer::ActionKind::confirm)continue;
        }
        if(action.kind==at1_pointer::ActionKind::none)continue;
        if(!kernel::set_shop_pointer_focus(c,pc,b.owner,b.stack,action.ordinal,action.item_id,scrolling)){revoke();return;}
        if(scrolling){shop_.cancel();shop_presented_valid_=false;transport_.clear();}
        else{shop_pending_=true;shop_pending_frame_=frame_;}
        return;
    }
}
void Coordinator::items_observe(Cpu &c, std::uint32_t pc, std::span<const std::uint8_t> ram) {
    if (!enabled_) return;
    const auto sp=c.r[29].w[0];
    if(pc==0x2c54a4 || pc==0x2c54bc) {
        // Full source unit and ELF are pinned by instrumentation. At runtime,
        // ready/retire must still be the original stack-owner continuation.
        if (u32(ram,pc)!=(pc==0x2c54a4 ? 0x03a0202du : 0x2e100001u)) { cancel(); return; }
        items_.lifetime(pc,sp);
    }
    frame_boundary(ram);
    if(owner_==Owner::shop){
        const auto b=shop_confirmation_binding(ram);if(!b.active)return;
        if(pc==0x2bec78){
            if(u32(ram,pc)!=0x27bdffa0){cancel();return;}
            shop_confirm_collected_valid_=false;
            shop_confirm_.begin(ram,b,collection_token_,{0,0,65536,65536,viewport_},c.r[5].w[0],c.r[31].w[0]);return;
        }
        if(pc==0x2bee10){
            if(u32(ram,pc)!=0xdfb00010){cancel();return;}
            shop_confirm_collected_valid_=shop_confirm_.finish(ram,sp,c.r[16].w[0],shop_confirm_collected_);return;
        }
        if(pc!=0x2bec40)return;
        if(u32(ram,pc)!=0x27bdfff0){cancel();return;}
        if(u32(ram,0xadea30)||u32(ram,0xadea28)) {
            shop_confirm_pending_=-1;transport_.clear();return;
        }
        if(shop_confirm_pending_!=-1){if(frame_<shop_confirm_presented_.frame||frame_-shop_confirm_presented_.frame>2)revoke();return;}
        if(!shop_confirm_presented_valid_||frame_<shop_confirm_presented_.frame||frame_-shop_confirm_presented_.frame>2)return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        if(command.action==desktop_input::PointerAction::cancel){
            if((shop_confirm_presented_.selector_flags&0x400)&&c.r[4].w[0]==b.owner+1048&&c.r[16].w[0]==b.owner&&std::uint64_t(sp)+64==b.stack&&
               range(ram,sp,16)&&u32(ram,sp+8)==0x13cd18&&
               c.r[31].w[0]==(b.phase==1?0x2dbfe8u:b.phase==7?0x2dc788u:0x2dd13cu)&&
               at1_shop_pointer::confirmation_matches(ram,shop_confirm_presented_,shop_confirm_presented_.selected))shop_confirm_pending_=-2;
            return;
        }
        if(command.action!=desktop_input::PointerAction::activate)return;
        const int target=shop_confirm_.hit(ram,shop_confirm_presented_,command.x,command.y,viewport_);
        if(target<0)return;
        if(!kernel::select_shop_confirmation(c,b.owner,b.stack,target)){revoke();return;}
        shop_confirm_pending_=target;return;
    }
    if(owner_==Owner::items_confirmation) {
        const auto b=items_.binding();
        if(pc==0x2bec78) {
            if(u32(ram,pc)!=0x27bdffa0){cancel();return;}
            item_confirm_collected_valid_=false;
            item_confirm_.begin(ram,b,collection_token_,{0,0,65536,65536,viewport_},c.r[5].w[0],c.r[31].w[0]);return;
        }
        if(pc==0x2bee10) {
            if(u32(ram,pc)!=0xdfb00010){cancel();return;}
            item_confirm_collected_valid_=item_confirm_.finish(ram,sp,c.r[16].w[0],item_confirm_collected_);return;
        }
        if(pc!=0x2bec40)return;
        if(u32(ram,pc)!=0x27bdfff0){cancel();return;}
        if(u32(ram,0xadea30)||u32(ram,0xadea28)) {
            item_confirm_pending_=-1;transport_.clear();return;
        }
        if(item_confirm_pending_!=-1){if(frame_<item_confirm_presented_.frame||frame_-item_confirm_presented_.frame>2)revoke();return;}
        if(!item_confirm_presented_valid_||frame_<item_confirm_presented_.frame||frame_-item_confirm_presented_.frame>2)return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        if(command.action==desktop_input::PointerAction::cancel){
            if((item_confirm_presented_.selector_flags&0x400)&&c.r[4].w[0]==b.owner+28224&&c.r[16].w[0]==b.owner&&
               c.r[31].w[0]==0x2c5224&&std::uint64_t(sp)+176==b.owner&&range(ram,sp,176)&&
               u32(ram,sp+16)==0x13cd18&&(u32(ram,sp+64)==0x2c4f90||u32(ram,sp+64)==0x2c5010)&&
               u32(ram,sp+112)==0x13cd18&&u32(ram,sp+160)==0x2c54b0&&
               at1_items_confirmation::matches_after_focus(ram,item_confirm_presented_,item_confirm_presented_.selected))item_confirm_pending_=-2;
            return;
        }
        if(command.action!=desktop_input::PointerAction::activate)return;
        const auto target=item_confirm_.hit(ram,b,item_confirm_presented_,command.x,command.y,viewport_);
        if(target<0)return;
        if(!kernel::select_items_confirmation(c,b.owner,target)){revoke();return;}
        item_confirm_pending_=target;return;
    }
    if(owner_!=Owner::items)return;
    const auto binding=items_.binding();
    if(pc==0x2c44cc) {
        if(u32(ram,pc)!=0x27bdffc0) {cancel();return;}
        item_tabs_collected_valid_=false;
        if(widescreen_)at1_widescreen::session().begin_category_capture();
        category_packet_proven_=item_tabs_.begin(ram,binding,collection_token_,
            {widescreen_?8192.0:0.0,0,widescreen_?49152.0:65536.0,65536,viewport_},c.r[5].w[0],c.r[31].w[0]);return;
    }
    if(pc==0x2c479c) {
        if(u32(ram,pc)!=0xdfb00000) {cancel();return;}
        item_tabs_collected_valid_=item_tabs_.finish(ram,sp,c.r[19].w[0],item_tabs_collected_);return;
    }
    if(pc==0x2c4ad0) {
        if(u32(ram,pc)!=0x8e2f72f8) {cancel();return;}
        if(items_deferred_.valid||items_pending_||!item_tabs_presented_valid_||frame_<item_tabs_presented_.frame||
           frame_-item_tabs_presented_.frame>2||u32(ram,0xadea30)||u32(ram,0xadea28))return;
        desktop_input::PointerCommand command{};
        if(!transport_.take(frame_,menu_surface_,command))return;
        const int tab=command.action==desktop_input::PointerAction::activate?
            item_tabs_.hit(ram,binding,item_tabs_presented_,command.x,command.y,viewport_):-1;
        if(tab<0) {items_deferred_={int(command.action),command.x,command.y,true};return;}
        if(tab==item_tabs_presented_.selected)return;
        if(!kernel::select_items_category(c,binding.owner,tab)) {revoke();return;}
        // Original category rebuild is next. Retire old rows, not inventory data.
        revoke();return;
    }
    if(pc!=0x2c4ca8) return;
    if(u32(ram,pc)!=0x000f7840) { cancel(); return; }
    const auto b=items_.binding();
    if(c.r[17].w[0]!=b.owner || (!items_.active(ram)&&!items_.empty_active(ram))) { revoke(); return; }
    // The native generic selector runs before phase-zero mapping. A click
    // therefore survives exactly until the next selector evaluation, never
    // rewriting the global pad word or manufacturing an inventory ID.
    if(items_pending_) {
        if(frame_>=items_pending_frame_ && frame_-items_pending_frame_<=2) return;
        items_.cancel(); items_pending_=false;
    }
    if(!items_presented_valid_ || frame_<items_presented_.frame || frame_-items_presented_.frame>2 ||
       u32(ram,0xadea30) || u32(ram,0xadea28)) { items_.cancel(); items_deferred_={}; transport_.clear(); return; }
    desktop_input::PointerCommand command{};
    const auto take=[&] {
        if(items_deferred_.valid) {
            command.action=static_cast<desktop_input::PointerAction>(items_deferred_.action);
            command.x=items_deferred_.x;command.y=items_deferred_.y;items_deferred_={};return true;
        }
        return transport_.take(frame_,menu_surface_,command);
    };
    for(unsigned n=0;n<16 && take();++n) {
        if(command.action==desktop_input::PointerAction::cancel){
            if(items_presented_.count==0&&(!item_tabs_presented_valid_||!at1_items_categories::matches(ram,item_tabs_presented_))){revoke();return;}
            at1_pointer::Event e{at1_pointer::EventKind::cancel,double(command.x),double(command.y),items_presented_.frame,viewport_};
            if(c.r[16].w[0]==b.owner+1524&&std::uint64_t(sp)+96==b.owner&&c.r[31].w[0]==0x2c4ad0&&range(ram,sp,84)&&u32(ram,sp+32)==0x13cd18&&u32(ram,sp+80)==0x2c54b0&&items_.cancel_input(e,items_presented_,b,ram,{pc,b.owner})){items_pending_=true;items_pending_frame_=frame_;}
            return;
        }
        if(command.action==desktop_input::PointerAction::increment || command.action==desktop_input::PointerAction::decrement) {
            at1_pointer::Event e{at1_pointer::EventKind::move,double(command.x),double(command.y),items_presented_.frame,viewport_};
            const auto a=items_.scroll(e,command.action==desktop_input::PointerAction::increment ? -1 : 1,items_presented_,b,ram,{pc,b.owner});
            if(a.kind!=at1_pointer::ActionKind::focus) continue;
            if(!kernel::scroll_items_pointer_focus(c,pc,b.owner,a.ordinal,a.item_id)) { revoke(); return; }
            // Native setter may move the viewport. No click can reuse old rows,
            // and wheel navigation never turns into an item-use confirmation.
            items_.cancel();items_presented_valid_=false;transport_.clear();return;
        }
        if(command.action!=desktop_input::PointerAction::activate || command.x<0 || command.x>=65536 ||
           command.y<0 || command.y>=65536) { items_.cancel(); continue; }
        at1_pointer::Event e{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),items_presented_.frame,viewport_};
        if(items_.handle(e,items_presented_,b,ram,{pc,b.owner}).kind!=at1_pointer::ActionKind::focus) continue;
        e.kind=at1_pointer::EventKind::primary_up;
        const auto action=items_.handle(e,items_presented_,b,ram,{pc,b.owner});
        if(action.kind!=at1_pointer::ActionKind::confirm) continue;
        if(!kernel::set_items_pointer_focus(c,pc,b.owner,action.ordinal,action.item_id)) { revoke(); return; }
        items_pending_=true; items_pending_frame_=frame_; return;
    }
}
std::uint32_t Coordinator::selector_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original){return selector_operand(c,ram,original,false);}
std::uint32_t Coordinator::selector_cancel_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original){return selector_operand(c,ram,original,true);}
std::uint32_t Coordinator::battle_ring_read(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original,std::uint32_t pc){
    frame_boundary(ram);
    if(owner_!=Owner::battle||battle_identity_.stage!=at1_battle_pointer::Stage::command||!battle_pending_)return original;
    const bool held=pc==0x2b9dc0||pc==0x2b9ddc;
    const auto operand=battle_.ring_navigation_read(ram,battle_identity_,
        {pc,held?c.r[16].w[0]:c.r[4].w[0],c.r[29].w[0],held?u32(ram,c.r[29].w[0]+16):c.r[31].w[0]},
        {frame_,viewport_,available_,true},original);
    if(battle_.wheel_pending())return operand;
    battle_pending_=false;
    if(operand!=original){battle_collected_valid_=battle_presented_valid_=false;battle_acked_={};battle_ack_slot_=0;transport_.clear();at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);}
    return operand;
}
std::uint32_t Coordinator::battle_navigation_pressed(Cpu&c,std::span<std::uint8_t> ram,std::uint32_t original,bool down){return selector_operand(c,ram,original,false,down?0x1e27d4u:0x1e2754u);}
std::uint32_t Coordinator::selector_operand(Cpu &c, std::span<std::uint8_t> ram, std::uint32_t original,bool cancelling,std::uint32_t navigation_pc) {
    frame_boundary(ram);
    if(navigation_pc&&owner_!=Owner::battle)return original;
    if(cancelling&&owner_!=Owner::battle&&owner_!=Owner::recipe&&owner_!=Owner::main_menu&&owner_!=Owner::shop&&owner_!=Owner::items_target&&owner_!=Owner::items_confirmation&&owner_!=Owner::items)return original;
    if(owner_==Owner::shop) {
        const bool cancel_pending=shop_confirm_pending_==-2||(shop_pending_&&shop_.cancel_pending());
        // Native input wins even if its confirm branch returns before the cancel read.
        if((shop_confirm_pending_!=-1||shop_pending_)&&(original||u32(ram,0xadea30)||u32(ram,0xadea28))){revoke();return original;}
        if(cancelling!=cancel_pending)return original;
        if(shop_confirm_pending_!=-1){
            const auto b=shop_confirmation_binding(ram);const auto sp=c.r[29].w[0];
            if(original||u32(ram,0xadea30)||u32(ram,0xadea28)){revoke();return original;}
            const int target=shop_confirm_pending_;shop_confirm_pending_=-1;
            const bool valid=b.active && b==shop_confirm_presented_.binding && shop_confirm_presented_valid_ &&
                c.r[4].w[0]==b.owner+1076 && c.r[31].w[0]==0x2bec6c && std::uint64_t(sp)+96==b.stack && range(ram,sp,64) &&
                u32(ram,sp+16)==(b.phase==1?0x2dbfe8u:b.phase==7?0x2dc788u:0x2dd13cu) && u32(ram,sp+40)==0x13cd18 &&
                frame_>=shop_confirm_presented_.frame && frame_-shop_confirm_presented_.frame<=2 &&
                at1_shop_pointer::confirmation_matches(ram,shop_confirm_presented_,target==-2?shop_confirm_presented_.selected:target);
            revoke();return valid?original|(target==-2?0x4000u:0x2000u):original;
        }
        if(!shop_pending_)return original;
        if(original||u32(ram,0xadea30)||u32(ram,0xadea28)){revoke();return original;}
        const auto b=shop_binding(ram);
        if(!b.active || !shop_presented_valid_ || frame_<shop_pending_frame_ || frame_-shop_pending_frame_>2){revoke();return original;}
        const auto result=shop_.pressed_read(ram,b,{cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        shop_pending_=false;shop_.cancel();shop_presented_valid_=false;transport_.clear();return result;
    }
    if(owner_==Owner::items_target){
        if(item_target_pending_==-1)return original;
        const auto b=item_target_.binding();const auto sp=c.r[29].w[0];
        if(original||u32(ram,0xadea30)||u32(ram,0xadea28)){revoke();return original;}
        if(cancelling!=(item_target_pending_==-2))return original;
        if(c.r[4].w[0]!=b.owner+44496||c.r[31].w[0]!=0x2c21ac||std::uint64_t(sp)+128!=b.owner)return original;
        const int target=item_target_pending_;item_target_pending_=-1;
        const bool valid=item_target_presented_valid_&&frame_>=item_target_presented_.frame&&frame_-item_target_presented_.frame<=2&&
            u32(ram,sp+32)==(item_target_presented_.phase==1?0x328414u:0x328070u)&&u32(ram,sp+64)==0x13cd18&&u32(ram,sp+112)==0x328620&&
            at1_items_target::matches_after_focus(ram,item_target_presented_,target==-2?item_target_presented_.selected:target);
        revoke();return valid?original|(target==-2?0x4000u:0x2000u):original;
    }
    if(owner_==Owner::items_confirmation) {
        if(item_confirm_pending_==-1)return original;
        const auto b=items_.binding();const auto sp=c.r[29].w[0];
        if(original||u32(ram,0xadea30)||u32(ram,0xadea28)){revoke();return original;}
        if(cancelling!=(item_confirm_pending_==-2))return original;
        if(c.r[4].w[0]!=b.owner+28252||c.r[31].w[0]!=0x2bec6c||std::uint64_t(sp)+208!=b.owner)return original;
        const int target=item_confirm_pending_;item_confirm_pending_=-1;
        const bool valid=item_confirm_presented_valid_&&frame_>=item_confirm_presented_.frame&&frame_-item_confirm_presented_.frame<=2&&
            u32(ram,sp+16)==0x2c5224&&u32(ram,sp+48)==0x13cd18&&
            at1_items_confirmation::matches_after_focus(ram,item_confirm_presented_,target==-2?item_confirm_presented_.selected:target);
        revoke();return valid ? original|(target==-2?0x4000u:0x2000u) : original;
    }
    if (owner_==Owner::items) {
        if(!items_pending_) return original;
        if(original || u32(ram,0xadea30) || u32(ram,0xadea28)) { revoke(); return original; }
        if(cancelling!=items_.cancel_pending())return original;
        // The category selector executes first in the same Items main update.
        // It must not consume the list's pending pulse. Only the authenticated
        // generic-list read is the one-shot consumer.
        const auto binding=items_.binding();
        if(c.r[4].w[0]!=binding.owner+2762 || c.r[31].w[0]!=0x1422b0 ||
           std::uint64_t(c.r[29].w[0])+128!=binding.owner) return original;
        items_pending_=false;
        if(!items_presented_valid_ || (items_presented_.count==0&&(!item_tabs_presented_valid_||!at1_items_categories::matches(ram,item_tabs_presented_))) ||
           frame_<items_pending_frame_ || frame_-items_pending_frame_>2) { revoke(); return original; }
        const auto operand=items_.pressed_read(ram,items_.binding(),
            {cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        items_.cancel(); items_presented_valid_=false; transport_.clear();
        return operand;
    }
    if (owner_==Owner::battle) {
        if (!battle_pending_) return original;
        if(original || u32(ram,0xadea30) || u32(ram,0xadea28)){revoke();return original;}
        if(bool(navigation_pc)!=battle_.wheel_pending() || cancelling!=battle_.cancel_pending())return original;
        const auto operand=battle_.pressed_read(ram,battle_identity_,
            {navigation_pc?navigation_pc:(battle_identity_.stage==at1_battle_pointer::Stage::target ? (cancelling?0x1e2730u:0x1e2710u) : 0x11e870u),
             c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},
            {frame_,viewport_,available_,true},original);
        if(navigation_pc && battle_.wheel_pending())return operand;
        battle_pending_=false;
        if (operand!=original) {
            if(!navigation_pc)consumed_battle_=battle_identity_.generation;
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            if(navigation_pc){
                // Selection moves within the same source-owned stage. Retire
                // pointer images/commands, not its authenticated keyboard lease.
                battle_.cancel();battle_collected_valid_=battle_presented_valid_=false;
                battle_acked_={};battle_ack_slot_=0;transport_.clear();return operand;
            }
        }
        revoke(); return operand;
    }
    if (owner_==Owner::recipe) {
        if (!recipe_pending_) return original;
        // Native confirm may return before the separate cancel read.
        if(original || u32(ram,0xadea30) || u32(ram,0xadea28)){revoke();return original;}
        if(cancelling!=recipe_.cancel_pending())return original;
        recipe_pending_=false;
        const auto b=recipe_.binding();
        if (original || u32(ram,0xadea30) || u32(ram,0xadea28) || !recipe_presented_valid_ ||
            frame_<recipe_presented_.frame || frame_-recipe_presented_.frame>2 ||
            c.r[19].w[0]!=b.owner || std::uint64_t(c.r[29].w[0])+64!=recipe_update_sp_) { revoke(); return original; }
        const auto operand=recipe_.pressed_read(ram,b,{cancelling?0x11e900u:0x11e870u,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},original);
        if (operand!=original) {
            consumed_recipe_=b.generation;
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        }
        revoke(); return operand;
    }
    if (owner_==Owner::choice) {
        const auto binding=choice_.binding();
        if (!choice_presented_valid_ || c.r[4].w[0]!=choice_presented_.menu+28 ||
            consumed_choice_==binding.generation) return original;
        if (!(binding==choice_presented_.binding)) { revoke(); return original; }
        // Preserve the native edge/held navigation before touching focus. A
        // queued pointer command must not replace Cancel or replay afterwards.
        if (original || u32(ram,0xadea30) || u32(ram,0xadea28)) {
            choice_bridge_.cancel();
            desktop_input::PointerCommand discarded{};
            for(unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,discarded);++n) {}
            return original;
        }
        if (frame_<choice_presented_.frame || frame_-choice_presented_.frame>2) {
            choice_bridge_.cancel();choice_presented_valid_=false;transport_.clear();return original;
        }
        desktop_input::PointerCommand command{};
        for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
            choice_bridge_.cancel();
            if (command.action!=desktop_input::PointerAction::activate || command.x<0 || command.x>=65536 ||
                command.y<0 || command.y>=65536) continue;
            at1_pointer::Event event{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),choice_presented_.frame,viewport_};
            if (choice_bridge_.handle(event,choice_presented_,binding,ram,c.r[4].w[0]).kind!=at1_pointer::ActionKind::focus) continue;
            event.kind=at1_pointer::EventKind::primary_up;
            const auto action=choice_bridge_.handle(event,choice_presented_,binding,ram,c.r[4].w[0]);
            if (action.kind==at1_pointer::ActionKind::confirm) {
                at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
                consumed_choice_=binding.generation; revoke(); return action.pressed_mask;
            }
        }
        return original;
    }
    const auto live=main_menu_binding();
    // A native edge must discard a queued cancel before an early confirm return.
    if (owner_==Owner::main_menu && (original || u32(ram,0xadea30) || u32(ram,0xadea28))) {
        main_cancel_pending_=false; main_cancel_image_={}; menu_.cancel();
        desktop_input::PointerCommand discarded{};
        for(unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,discarded);++n) {}
        return original;
    }
    if (owner_!=Owner::main_menu || !presented_valid_ || consumed_menu_==live.generation ||
        c.r[4].w[0]!=live.menu+28 || c.r[31].w[0]!=0x2bec6c ||
        std::uint64_t(c.r[29].w[0])+32!=live.menu || u32(ram,c.r[29].w[0]+16)!=0x2bf5b0) {
        main_cancel_pending_=false;main_cancel_image_={};return original;
    }
    if (frame_<presented_.frame || frame_-presented_.frame>2) {
        // Retire only this obsolete click image. The separately authenticated
        // menu lifetime still owns a held keyboard direction and game repeat.
        main_cancel_pending_=false;menu_.cancel();presented_valid_=false;transport_.clear();return original;
    }
    const at1_crafting_pointer::SelectorCall cancel_call{0x11e830,c.r[4].w[0],c.r[29].w[0]+16,c.r[31].w[0]};
    if (cancelling) {
        if (!main_cancel_pending_) return original;
        const auto image=main_cancel_image_;main_cancel_pending_=false;
        const bool valid=frame_>=image.frame && frame_-image.frame<=2 &&
            menu_.cancel_input({at1_pointer::EventKind::cancel,0,0,image.frame,viewport_},image,live,ram,cancel_call);
        if(valid) consumed_menu_=live.generation;
        revoke();
        if(valid) at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        return valid?0x4000u:original;
    }
    if(main_cancel_pending_) return original;
    desktop_input::PointerCommand command{};
    for (unsigned n=0;n!=16 && transport_.take(frame_,menu_surface_,command);++n) {
        menu_.cancel();
        if(command.action==desktop_input::PointerAction::cancel) {
            if(menu_.cancel_input({at1_pointer::EventKind::cancel,0,0,presented_.frame,viewport_},presented_,live,ram,cancel_call)) {
                main_cancel_image_=presented_;main_cancel_pending_=true;transport_.clear();return original;
            }
            continue;
        }
        if (command.action!=desktop_input::PointerAction::activate || command.x<0 || command.x>=65536 ||
            command.y<0 || command.y>=65536) continue;
        // Operand is after the native selector prologue (sp -= 16). Reconstruct
        // its PRE-entry call stack; the semantic bridge checks the real caller.
        const at1_crafting_pointer::SelectorCall call{0x11e830,c.r[4].w[0],c.r[29].w[0]+16,c.r[31].w[0]};
        at1_pointer::Event event{at1_pointer::EventKind::primary_down,double(command.x),double(command.y),presented_.frame,viewport_};
        if (menu_.handle(event,presented_,live,ram,call).kind!=at1_pointer::ActionKind::focus) continue;
        event.kind=at1_pointer::EventKind::primary_up;
        const auto action=menu_.handle(event,presented_,live,ram,call);
        if (action.kind==at1_pointer::ActionKind::confirm) {
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            consumed_menu_=live.generation; revoke(); return action.pressed_mask;
        }
    }
    return original;
}
void Coordinator::before_draw(Cpu &c, std::span<const std::uint8_t> ram) {

    frame_boundary(ram); if (owner_==Owner::dialogue) dialogue_.before_draw(c,ram);
}
void Coordinator::after_draw(Cpu &c, std::span<const std::uint8_t> ram) {
    frame_boundary(ram); if (owner_==Owner::dialogue) dialogue_.after_draw(c,ram);
}
bool Coordinator::native_lifetime(std::span<const std::uint8_t> ram, std::uint32_t pc, std::uint32_t slot) {
    if (!enabled_) return false;
    const bool result=dialogue_.native_lifetime(ram,pc,slot);

    frame_boundary(ram); return result;
}
std::uint32_t Coordinator::pressed_read(Cpu &c, std::span<const std::uint8_t> ram, std::uint32_t original) {
    frame_boundary(ram);
    return owner_==Owner::dialogue ? dialogue_.pressed_read(ram,0x13ebcc,c.r[15].w[0]-5584u,
                                                          c.r[4].w[0],frame_,original) : original;
}
void Coordinator::on_frame_submitted(std::span<const std::uint8_t> ram, std::uint64_t frame, bool viewport_matches) {
    // system::vblank increments g_frames BEFORE on_vblank/post_present. Seal
    // the existing collection token FIRST; do not begin/reset the next interval.
    refresh(ram,false); flush(ram);
    if (!enabled_ || !clock_ok(frame) || frame<=last_submitted_ || collection_token_!=frame) { revoke(); return; }

    last_submitted_=frame;
    Submitted s{}; s.frame=frame; s.epoch=epoch_; s.owner=owner_;
    s.viewport_matches=viewport_matches;
    if(owner_==Owner::pc_page) {
        s.valid=at1_system_menu::pointer_collect(frame,viewport_,s.pc);
    } else if(owner_==Owner::music_hall) {
        s.valid=music_collected_frame_==frame && music_collected_.object && music_collected_==music_binding(ram);
        if(s.valid)s.music=music_collected_;
    } else if(owner_==Owner::grathnode) {
        s.valid=grathnode_collected_frame_==frame && grathnode_collected_.source.object && grathnode_collected_==grathnode_binding(ram);
        if(s.valid)s.grathnode=grathnode_collected_;
    } else if(owner_==Owner::reyvateil) {
        s.valid=reyvateil_collected_frame_==frame && reyvateil_collected_.source.object && reyvateil_collected_==reyvateil_binding(ram);
        if(s.valid)s.reyvateil=reyvateil_collected_;
    } else if(owner_==Owner::gallery) {
        s.valid=gallery_collected_frame_==frame && gallery_collected_.source.object && gallery_collected_==gallery_binding(ram);
        if(s.valid)s.gallery=gallery_collected_;
    } else if(owner_==Owner::movie_theater) {
        s.valid=movie_collected_frame_==frame && movie_collected_.object && movie_collected_==movie_binding(ram);
        if(s.valid)s.movie=movie_collected_;
    } else if(owner_==Owner::title_extra) {
        s.valid=extra_collected_frame_==frame && extra_collected_.object && extra_collected_==extra_binding(ram);
        if(s.valid)s.extra=extra_collected_;
    } else if(owner_==Owner::title) {
        s.valid=title_collected_frame_==frame && title_collected_.object && title_collected_==title_binding(ram);
        if(s.valid)s.title=title_collected_;
    } else if(owner_==Owner::save_slots) {
        s.valid=save_collected_frame_==frame && save_collected_.object && save_collected_==save_binding(ram);
        if(s.valid)s.save=save_collected_;
    } else if (native_menu_spec(owner_)!=nullptr) {
        s.valid=equipment_collected_frame_==frame && equipment_collected_.object &&
                equipment_collected_==keyboard_menu_binding(ram);
        if(s.valid) {
            s.equipment=equipment_collected_;
            s.shop_valid=owner_==Owner::shop && shop_collected_valid_ && shop_collected_.frame==frame && shop_collected_.binding==shop_binding(ram);
            if(s.shop_valid)s.shop=shop_collected_;
            s.quantity_valid=owner_==Owner::shop && quantity_collected_valid_ && quantity_collected_.frame==frame && quantity_collected_.binding==shop_quantity_binding(ram);
            if(s.quantity_valid)s.quantity=quantity_collected_;
            s.shop_confirmation_valid=owner_==Owner::shop && shop_confirm_collected_valid_ && shop_confirm_collected_.frame==frame && shop_confirm_collected_.binding==shop_confirmation_binding(ram);
            if(s.shop_confirmation_valid)s.shop_confirmation=shop_confirm_collected_;
        }
    } else if (owner_==Owner::main_menu) {
        s.valid=collected_valid_ && collected_.frame==frame && consumed_menu_!=collected_.binding.generation;
        if (s.valid) s.menu=collected_;
    } else if (owner_==Owner::battle) {
        s.valid=battle_collected_valid_ && battle_collected_.frame==frame && consumed_battle_!=battle_collected_.binding.generation;
        if (s.valid) s.battle=battle_collected_;
    } else if(owner_==Owner::items_target) {
        s.valid=item_target_collected_valid_&&item_target_collected_.frame==frame&&at1_items_target::active(ram,item_target_.binding());
        if(s.valid){s.item_target=item_target_collected_;s.target_packet_proven=target_packet_proven_;}

    } else if(owner_==Owner::items_confirmation) {
        s.valid=item_confirm_collected_valid_&&item_confirm_collected_.frame==frame&&at1_items_confirmation::active(ram,items_.binding());
        if(s.valid)s.item_confirm=item_confirm_collected_;
    } else if (owner_==Owner::items) {
        s.items_list_valid=items_collected_valid_ && items_collected_.frame==frame && items_.active(ram);
        s.items_tabs_valid=item_tabs_collected_valid_ && item_tabs_collected_.frame==frame && at1_items_categories::active(ram,items_.binding());
        // Snapshot empty input state in the same immutable submission as the
        // category image; presentation must not manufacture it from newer RAM.
        if(!s.items_list_valid&&s.items_tabs_valid)
            s.items_empty_valid=items_.empty_snapshot(ram,frame,item_tabs_collected_.viewport,s.items);
        s.valid=s.items_list_valid||s.items_tabs_valid;
        if(s.items_list_valid) { s.items=items_collected_; s.list_packet_proven=items_packet_proven_; }
        if(s.items_tabs_valid) {s.item_tabs=item_tabs_collected_;s.category_packet_proven=category_packet_proven_;}
    } else if (owner_==Owner::recipe) {
        s.valid=recipe_collected_valid_ && recipe_collected_.frame==frame && consumed_recipe_!=recipe_collected_.binding.generation;
        if (s.valid) { s.recipe=recipe_collected_; s.list_packet_proven=recipe_packet_proven_; }
    } else if (owner_==Owner::choice) {
        s.valid=choice_collected_valid_ && choice_collected_.frame==frame && consumed_choice_!=choice_collected_.binding.generation;
        if (s.valid) s.choice=choice_collected_;
    }
    else if (owner_==Owner::dialogue) {
        if (const auto *draw=dialogue_.completed(); draw && draw->frame==frame) { s.valid=true; s.dialogue=*draw; }
    }
    shop_confirm_collected_valid_=false;quantity_collected_valid_=false;shop_collected_valid_=false;item_target_collected_valid_=item_confirm_collected_valid_=item_tabs_collected_valid_=items_collected_valid_=collected_valid_=choice_collected_valid_=recipe_collected_valid_=battle_collected_valid_=false;
    save_collected_={};save_collected_frame_=0;equipment_collected_={};equipment_collected_frame_=0;title_collected_={};title_collected_frame_=0;extra_collected_={};extra_collected_frame_=0;music_collected_={};music_collected_frame_=0;movie_collected_={};movie_collected_frame_=0;gallery_collected_={};gallery_collected_frame_=0;grathnode_collected_={};grathnode_collected_frame_=0;reyvateil_collected_={};reyvateil_collected_frame_=0;
    collection_token_=frame+1; dialogue_.begin_frame(collection_token_);
    bool full=false;
    {
        std::lock_guard lock(mutex_);
        auto free=std::find_if(submitted_.begin(),submitted_.end(),[](const auto &x){return !x.frame;});
        full=free==submitted_.end();
        if (!full) *free=s;
    }
    if (full) revoke(); // bounded refusal, never latest-draw fallback
}
bool Coordinator::on_frame_presented(std::uint64_t frame, bool success) {
    std::lock_guard lock(mutex_);
    if (frame<=last_ack_) return false;
    for (auto &s:submitted_) if (s.frame==frame) {
        s.acknowledged=true; s.success=success; last_ack_=frame; return true;
    }
    return false; // retired/unsubmitted ACK cannot clear the next owner
}
Coordinator &session() {
    static Coordinator coordinator(desktop_input::pointer_bridge(),at1_pointer::session(),at1_dialogue_pointer::session());
    return coordinator;
}
} // namespace ps2::at1_desktop_pointer











