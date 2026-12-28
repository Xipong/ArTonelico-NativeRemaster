// Included by the shared EE scheduler after its thread operations.
#include "ps2/text_guest_heap.hpp"
#include "ps2/recipe_pointer_setter.hpp"
#include "ps2/items_category_setter.hpp"
#include "ps2/items_confirmation_setter.hpp"
#include "ps2/battle_pointer_setter.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_battle_initiative.hpp"
#include "at1_actor_projection.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_battle_targets_source.hpp"
#include "at1_model_collection.hpp"
#include "at1_game_cadence.hpp"
#include "at1_projected_strip.hpp"
#include "at1_dynamic_blend.hpp"
#include "at1_event_vm.hpp"
#include <chrono>
#include <thread>

namespace ps2::kernel {
namespace {
std::thread::id g_ee_thread;
bool g_text_call = false, g_text_attempted = false, g_text_owned = false;
bool g_recipe_call = false, g_battle_call = false;
}

bool allocate_text_blob(Cpu &c, std::uint32_t continuation, std::uint32_t bytes,
                        std::span<const TextProtectedSpan> protected_spans,
                        std::uint32_t &base, std::string &error) {
    base = 0; error.clear();
    auto refuse = [&](const char *s) { error = s; return false; };
    auto ram = [](std::uint32_t p, std::uint64_t n) { return p >= 0x100000 && p < kRamSize && n <= kRamSize-p; };
    auto overlaps = [](std::uint32_t p, std::uint32_t n, std::uint32_t q, std::uint32_t m) {
        return std::uint64_t(p) < std::uint64_t(q)+m && std::uint64_t(q) < std::uint64_t(p)+n;
    };
    Thread *t = current();
    if (&c != &g_cpu || std::this_thread::get_id() != g_ee_thread || !t || t->status != kRun || t->wait != kWaitNone)
        return refuse("text heap requires real CPU/running EE thread, not waiting");
    std::uint32_t expected=0;
    switch(continuation){
        case 0x13f2e8:expected=0xae300040;break; // dialogue before measure
        case 0x18bdd0:expected=0x27bdffb0;break; // source-bound EVD choices
        case 0x132af0:expected=0x27bdf780;break; // UI measure before prologue
        case 0x13233c:expected=0x27bdf790;break; // UI draw before prologue
        case 0x12d638:expected=0x0c04b0a9;break; // Save/Load location draw
    }
    if (!expected || c.r[28].w[0] != 0xa7ea70 || ld32(continuation) != expected)
        return refuse("text heap exact retail continuation/GP binding");
    if (g_text_call || g_recipe_call || g_battle_call || g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() || halted())
        return refuse("text heap handler/reentrancy/scheduler guard");
    if (g_text_attempted) return refuse("text heap one attempt per guest boot");
    if (!bytes || bytes > (4u<<20) || (bytes & 15)) return refuse("text blob padded size bound");
    if (!ram(c.r[29].w[0], 16) || (c.r[29].w[0] & 15) || (c.cop0[12] & 7) != 1)
        return refuse("text heap stack/exception/interrupt guard");
    for (auto s : protected_spans) if (!ram(s.address, s.size)) return refuse("text protected span bound");
    const auto heap = ld32(0x8fb7f8);
    if (!ram(heap, 16) || ld32(0x8fbc58) != 0 || ld32(0x8fbc5c) != 0 || !ld32(0x8fb808) || !ld32(0x8fb80c))
        return refuse("text heap not initialized or allocator critical section held");
    if (ld32(0x100388) != 0x27bdfff0 || !has_code(0x100388) || !has_code(0x3d5350))
        return refuse("text allocator code binding/coverage");
    // Save the ENTIRE EE ABI, not ThreadContext's partial thread-switch subset.
    // Only budget/time is intentionally not rolled back. No allocation on a Cpu copy.
    const Cpu saved = c;
    const int identity = g_current, wait_id = t->wait_id;
    const auto started = now();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    g_text_attempted = g_text_call = g_in_handler = true;
    g_guest_calls.push_back(0x100388);
    c.r[4].sd[0] = 16; c.r[5].sd[0] = bytes; c.r[6].sd[0] = c.r[7].sd[0] = 0;
    c.r[29].sd[0] = kKernelStackTop; c.r[31].sd[0] = kHandlerReturn;
    c.pc = 0x100388;
    set_budget(c, 20000); // advances the real global clock from the caller's budget
    auto fatal = [&](const char *s) -> void {
        // Guest heap metadata MAY be partially changed: never restore & fall through.
        halt(s); throw std::runtime_error(s);
    };
    try {
        unsigned dispatches = 0;
        for (;;) {
            c.pc &= ~kUnwind;
            if (c.pc == kHandlerReturn) break;
            if (halted() || now()-started > 2000000 || std::chrono::steady_clock::now() >= deadline || ++dispatches > 512)
                fatal("AT1 text allocator incomplete/timeout; heap consistency unknown");
            if (g_current != identity || current() != t || t->status != kRun || t->wait != kWaitNone || t->wait_id != wait_id)
                fatal("AT1 text allocator changed thread/wait identity");
            if (c.budget <= 0) set_budget(c, 20000);
            dispatch(c, 0, 0);
        }
        if (halted() || now()-started > 2000000 || std::chrono::steady_clock::now() >= deadline ||
            g_current != identity || current() != t || t->status != kRun || t->wait != kWaitNone || t->wait_id != wait_id ||
            ld32(0x8fbc58) != 0 || ld32(0x8fbc5c) != 0 || c.cop0[12] != saved.cop0[12] || ld32(0x8fb7f8) != heap)
            fatal("AT1 text allocator return/interrupt/heap invariant failed");
        const auto result = c.r[2].w[0];
        if (result) {
            // Original ELF PT_LOAD incl BSS ends 0xd27c6a. Never alias RAM,
            // runtime low memory, any guest thread stack, source/descriptor/records.
            if ((result & 15) || result < 0xd27c70 || !ram(result, bytes)) fatal("AT1 text allocator returned invalid span");
            for (auto &[id, v] : g_threads) {
                (void)id;
                if (v.stack_size && overlaps(result, bytes, v.stack, v.stack_size)) fatal("AT1 text heap overlaps thread stack");
            }
            if (overlaps(result, bytes, saved.r[29].w[0], kRamSize-saved.r[29].w[0])) fatal("AT1 text heap overlaps live caller stack");
            for (auto s : protected_spans) if (overlaps(result, bytes, s.address, s.size)) fatal("AT1 text heap aliases source identity");
        }
        const auto charged_budget = c.budget;
        c = saved; c.pc = continuation; c.budget = charged_budget;
        g_guest_calls.pop_back(); g_text_call = g_in_handler = false;
        if (!result) return refuse("AT1 guest heap exhausted (completed NULL allocation)");
        base = result; g_text_owned = true; return true;
    } catch (...) {
        // Fatal process path, never pretend EE/RAM rollback. Keep guard latched.
        halt("AT1 checked text heap failed; cold process restart required");
        throw;
    }
}

// Keep each retail menu caller’s RAM and stack proof at its entry point.
static bool menu_ram(std::uint32_t address, std::uint32_t bytes) {
    return address >= 0x100000 && address <= kRamSize && bytes <= kRamSize - address;
}

static bool menu_owner(std::uint32_t address, std::uint32_t bytes) {
    return !(address & 15u) && menu_ram(address, bytes);
}

static bool thread_stack_contains(const Thread &thread, std::uint32_t first, std::uint32_t end) {
    return !thread.stack_size ||
           (first >= thread.stack && end <= std::uint64_t(thread.stack) + thread.stack_size);
}

static bool menu_call_stack(const Thread &thread, std::uint32_t sp, std::uint32_t below, std::uint32_t above,
                            std::uint32_t owner, std::uint32_t bytes) {
    if ((sp & 15u) || sp < 0xd27c90 || !menu_ram(sp - below, below + above)) return false;
    const auto first = sp - below, end = sp + above;
    return (first >= owner + bytes || owner >= end) && thread_stack_contains(thread, first, end);
}

static Thread *menu_thread(Cpu &c) {
    Thread *t = current();
    if (&c != &g_cpu || std::this_thread::get_id() != g_ee_thread || !t ||
        t->status != kRun || t->wait != kWaitNone || g_recipe_call || g_battle_call || g_text_call ||
        g_in_handler || !g_guest_calls.empty() || g_reschedule || !g_pending_alarms.empty() ||
        halted() || must_unwind() || (c.cop0[12] & 7) != 1) return nullptr;
    return t;
}

static Thread *menu_thread(Cpu &c, int reserve) {
    return c.budget >= reserve ? menu_thread(c) : nullptr;
}

static std::uint64_t code_fingerprint(unsigned address, unsigned bytes) {
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned i = 0; i < bytes; ++i) hash = (hash ^ ld8(address + i)) * 1099511628211ull;
    return hash;
}

template<class Args, class Result>
static void run_menu_setter(Cpu &c, Thread *t, unsigned setter, unsigned continuation,
                            int reserve, bool &in_call, Args set_args, Result result_valid) {
    const Cpu saved = c;
    const int thread_id = g_current, wait_id = t->wait_id;
    in_call = true;
    try {
        set_args();
        c.r[31].sd[0] = continuation;
        c.pc = setter;
        dispatch(c, 0, 0);
        if (halted() || c.pc != continuation || c.budget < 0 || c.budget >= saved.budget ||
            saved.budget - c.budget > reserve || g_current != thread_id || current() != t ||
            t->status != kRun || t->wait != kWaitNone || t->wait_id != wait_id ||
            c.r[29].w[0] != saved.r[29].w[0] || c.cop0[12] != saved.cop0[12] || !result_valid())
            throw std::runtime_error("AT1 checked menu setter invariant failed");
        const auto budget = c.budget;
        c = saved;
        c.budget = budget;
        in_call = false;
    } catch (...) {
        // Once the setter has written guest RAM it is too late to roll back.
        halt("AT1 menu setter partial execution; cold restart required");
        throw;
    }
}

static bool focus_list_row(Cpu &c, Thread *t, unsigned continuation, unsigned widget,
                           unsigned ids, int count, int rows, int ordinal, int item_id, bool scrolling) {
    const int scroll = static_cast<std::int16_t>(ld16(widget + 1092));
    const int selected = static_cast<std::int16_t>(ld16(widget + 1088));
    const int visible = std::min(count, rows);
    if (count < 1 || count > 566 || ordinal < 0 || ordinal >= count ||
        scroll < 0 || scroll > count - visible || selected < scroll || selected >= scroll + visible ||
        (!scrolling && (ordinal < scroll || ordinal >= scroll + visible)) ||
        (scrolling && (ordinal < selected - 16 || ordinal > selected + 16)) ||
        ld32(widget + 12) != unsigned(rows) || ld32(widget + 24) != unsigned(count) ||
        ld16(widget + 1082) != count || ld16(widget + 1084) != 1 || ld16(widget + 1086) != 0 ||
        ld16(widget + 1090) != visible || ld32(widget + 2144) != unsigned(scroll) ||
        !(ld16(widget + 1094) & 0x100) || item_id < 0 || item_id >= 566 ||
        ld16(ids + ordinal * 2) != item_id || !(ld8(widget + 58 + ordinal) & 1)) return false;
    if (scrolling)
        for (int i = std::min(selected, ordinal); i <= std::max(selected, ordinal); ++i)
            if (i != selected && !(ld8(widget + 58 + i) & 1)) return false;
    if (!has_code(0x142f00) || !has_code(0x11f31c) ||
        code_fingerprint(0x142f00, 0x84) != 0x23744eb3295ad997ull ||
        code_fingerprint(0x11f31c, 0xb4) != 0x5b50e20197d1ea9cull) return false;

    const int next_scroll = std::clamp(scroll, ordinal - visible + 1, ordinal);
    run_menu_setter(c, t, 0x142f00, continuation, 192, g_recipe_call, [&] {
        c.r[4].sd[0] = widget;
        c.r[5].sd[0] = ordinal;
    }, [&] {
        if (ld16(widget + 1088) != ordinal || ld16(widget + 1092) != next_scroll ||
            ld32(widget + 2144) != unsigned(next_scroll)) return false;
        for (int i = 0; i < rows; ++i)
            if (ld8(widget + 48 + i) != (i == ordinal - next_scroll ? 0 : 255)) return false;
        return true;
    });
    return true;
}

static bool move_menu_selector(Cpu &c, Thread *t, unsigned selector, unsigned continuation, int reserve,
                               int x, int y, int next_x, int next_y) {
    if (code_fingerprint(0x11efbc, 0x27c) != 0x08db822836cdaa01ull) return false;
    if (x != next_x || y != next_y) {
        run_menu_setter(c, t, 0x11efbc, continuation, reserve, g_recipe_call, [&] {
            c.r[4].sd[0] = selector;
            c.r[5].sd[0] = next_x - x;
            c.r[6].sd[0] = next_y - y;
            c.r[7].sd[0] = 0;
        }, [&] {
            return ld16(selector + 1028) == next_x && ld16(selector + 1030) == next_y;
        });
    }
    return true;
}

bool set_list_pointer_focus(Cpu &c,ListFocus request) {
    Thread *t=menu_thread(c,192);
    if (!t || c.r[28].w[0]!=0xa7ea70) return false;
    const auto [pc,owner,ordinal,id,scrolling,framework_stack]=request;
    const auto sp=c.r[29].w[0],ra=c.r[31].w[0];
    const auto valid_owner=[&](unsigned size) {
        return menu_owner(owner,size) && menu_call_stack(*t,sp,32,48,owner,size);
    };
    if (pc==0x2dc1f0 || pc==0x2dcc9c) {
        const unsigned phase=pc==0x2dc1f0 ? 3 : 10;
        const auto g=owner+2224;
        if (!valid_owner(73584) || c.r[4].w[0]!=owner || c.r[16].w[0]!=owner ||
            ra!=0x13cd18 || std::uint64_t(sp)+48!=framework_stack || ld32(pc)!=0x27bdfff0 ||
            ld16(owner)!=phase || ld16(owner+2)!=phase || (ld32(owner+4)&1) ||
            ld32(owner+8)!=owner || ld32(owner+12)!=0x2dbaf0 || ld32(owner+20)!=0x2dbba0 ||
            ld32(owner+24)!=0x2dbba8 || ld32(owner+432+phase*4)!=pc || ld32(g)!=0x429510) return false;
        return focus_list_row(c,t,pc,g,owner+63376,static_cast<std::int16_t>(ld16(g+68526)),
                              5,ordinal,id,scrolling);
    }

    // Only the two original getter continuations latch the filtered ordinal
    // in r15. The next guest instruction maps that ordinal to its item ID.
    if (framework_stack || (pc!=0x3132e8 && pc!=0x2c4ca8) || ld32(pc)!=0x000f7840) return false;
    if (pc==0x3132e8) {
        if (!valid_owner(0x2f630) || c.r[19].w[0]!=owner || c.r[17].w[0]!=owner+0x28000 ||
            (ra!=0x313154 && ra!=0x3132e4)) return false;
    } else {
        if (!valid_owner(29472) || c.r[17].w[0]!=owner || c.r[16].w[0]!=owner+1524 ||
            ra!=0x2c4ad0 || std::uint64_t(sp)+96!=owner || ld32(sp+32)!=0x13cd18 || ld32(sp+80)!=0x2c54b0 ||
            ld16(owner) || ld16(owner+2) || ld32(owner+1032)!=1 || ld32(owner+8)!=owner ||
            ld32(owner+20)!=0x2c48ec || ld32(owner+24)!=0x2c492c || ld32(owner+432)!=0x2c4aa4 ||
            ld32(owner+29432)>7 || ld16(owner+2556)!=ld32(owner+29432)) return false;
    }
    const auto list=owner+(pc==0x3132e8 ? 2400u : 2688u),widget=list+16;
    const auto mode=ld16(list+4);
    if ((mode!=3 && mode!=4) || c.r[15].sd[0]!=static_cast<std::int16_t>(ld16(widget+1088)) ||
        !focus_list_row(c,t,pc,widget,list+20416,static_cast<std::int16_t>(ld16(list+21550)),
                        10,ordinal,id,scrolling)) return false;
    c.r[15].sd[0]=ordinal;
    return true;
}

bool select_items_category(Cpu &c,std::uint32_t owner,int category) {
    Thread *t = menu_thread(c, 192);
    if (!t) return false;
    const auto sp=c.r[29].w[0], object=owner+1524, selector=object+4;
    if(!menu_owner(owner,29472)||category<0||category>7||
       c.r[17].w[0]!=owner||c.r[16].w[0]!=object||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x2c4ad0||std::uint64_t(sp)+96!=owner||(sp&15)||!menu_ram(sp,96)||
       ld32(sp+32)!=0x13cd18||ld32(sp+80)!=0x2c54b0||
       !thread_stack_contains(*t,sp,sp+48)||
       ld32(0x2c4ad0)!=0x8e2f72f8||!has_code(0x11efbc))return false;
    if(ld16(owner)||ld16(owner+2)||ld32(owner+1032)!=1||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2c48ec||ld32(owner+24)!=0x2c492c||ld32(owner+432)!=0x2c4aa4||ld32(object)!=0)return false;
    const int selected=static_cast<std::int16_t>(ld16(selector+1028));
    if(selected<0||selected>7||selected==category||c.r[2].sd[0]!=selected||ld32(owner+29432)!=unsigned(selected)||
       ld16(selector+1024)!=1||ld16(selector+1026)!=8||ld16(selector+1030)!=0||
       !(ld16(selector+1036)&0x100)||!(ld8(selector+category)&1))return false;
    if (!move_menu_selector(c, t, selector, 0x2c4ad0, 192, selected, 0, category, 0)) return false;
    c.r[2].sd[0] = category;
    return true;
}

static bool select_confirmation(Cpu &c, Thread *thread, unsigned dialog, unsigned continuation, int choice) {
    const auto selector = dialog + 28;
    if (ld32(dialog)!=0x417c30 || ld32(dialog+12)!=2 || ld8(dialog+1070)!=128 || ld32(dialog+1076)!=0x3f800000) return false;
    const int selected = static_cast<std::int16_t>(ld16(selector+1030));
    if (selected<0 || selected>1 || ld16(selector+1024)!=2 || ld16(selector+1026)!=1 || ld16(selector+1028)!=0 ||
        !(ld16(selector+1036)&0x100) || !(ld8(selector+choice)&1)) return false;
    return move_menu_selector(c, thread, selector, continuation, 192, 0, selected, 0, choice);
}

bool select_items_confirmation(Cpu &c,std::uint32_t owner,int choice) {
    Thread *t = menu_thread(c, 192);
    if (!t) return false;
    const auto sp=c.r[29].w[0], object=owner+28224;
    if(!menu_owner(owner,29472)||choice<0||choice>1||
       c.r[16].w[0]!=owner||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x2c5224||std::uint64_t(sp)+176!=owner||(sp&15)||!menu_ram(sp,176)||
       ld32(sp+16)!=0x13cd18||(ld32(sp+64)!=0x2c4f90&&ld32(sp+64)!=0x2c5010)||ld32(sp+112)!=0x13cd18||ld32(sp+160)!=0x2c54b0||
       !thread_stack_contains(*t,sp,sp+48)||
       ld32(0x2bec40)!=0x27bdfff0||!has_code(0x11efbc))return false;
    if(ld16(owner)!=1||ld16(owner+2)!=1||ld32(owner+1032)!=2||ld16(owner+834)!=0||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2c48ec||ld32(owner+24)!=0x2c492c||ld32(owner+36)!=0x2c514c||ld32(owner+436)!=0x2c5204)return false;
    return select_confirmation(c, t, object, 0x2c5224, choice);
}

bool select_shop_confirmation(Cpu &c,std::uint32_t owner,std::uint32_t framework_stack,int choice) {
    Thread *t = menu_thread(c, 192);
    if (!t || !menu_owner(owner,73584) || choice<0 || choice>1) return false;
    const auto sp=c.r[29].w[0], object=owner+1048;
    const auto phase=ld16(owner);
    const unsigned continuation=phase==1?0x2dbfe8u:phase==7?0x2dc788u:phase==14?0x2dd13cu:0u;
    if(!continuation||
       c.r[16].w[0]!=owner||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=continuation||std::uint64_t(sp)+64!=framework_stack||(sp&15)||sp<0xd27c90||!menu_ram(sp,64)||
       ld32(sp+8)!=0x13cd18||
       !thread_stack_contains(*t,sp,sp+64)||
       ld32(0x2bec40)!=0x27bdfff0||!has_code(0x11efbc))return false;
    if(ld16(owner+2)!=phase||(ld32(owner+4)&1)||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x2dbba0||ld32(owner+24)!=0x2dbba8||ld32(owner+28)!=17||
       ld32(owner+432+phase*4)!=(phase==1?0x2dbfd0u:phase==7?0x2dc770u:0x2dd124u))return false;
    return select_confirmation(c, t, object, continuation, choice);
}

bool select_items_target(Cpu &c,std::uint32_t owner,std::uint32_t parent,int choice) {
    Thread *t = menu_thread(c, 256);
    if (!t) return false;
    const auto sp=c.r[29].w[0],object=owner+1584,selector=object+42912;
    if(!menu_owner(owner,54976)||!menu_ram(parent,29472)||std::uint64_t(owner)+55072!=parent||choice<0||choice>=8||
       c.r[17].w[0]!=owner||c.r[16].w[0]!=object||c.r[4].w[0]!=object||c.r[28].w[0]!=0xa7ea70||
       c.r[31].w[0]!=0x328070||std::uint64_t(sp)+80!=owner||(sp&15)||!menu_ram(sp,80)||
       ld32(sp+16)!=0x13cd18||ld32(sp+64)!=0x328620||ld32(owner+54960)!=0x2c4f80||
       !thread_stack_contains(*t,sp,sp+80)||
       ld32(0x2c20cc)!=0x27bdffe0||!has_code(0x11efbc))return false;
    if(ld16(owner)!=0||ld16(owner+2)!=0||ld32(owner+1032)!=1||ld32(owner+8)!=owner||
       ld32(owner+20)!=0x327cdc||ld32(owner+24)!=0x327cfc||ld32(owner+32)!=0x327f84||ld32(owner+432)!=0x328050||
       ld16(parent)!=0||ld16(parent+2)!=0||ld32(parent+1032)!=1||ld32(parent+8)!=parent||
       ld32(parent+20)!=0x2c48ec||ld32(parent+24)!=0x2c492c||ld32(owner+54924)!=ld32(parent+29436)||
       ld16(object)!=0||ld16(object+16)!=0||ld16(object+42896)!=8||!(ld8(object+51456)&1))return false;
    const int x=static_cast<std::int16_t>(ld16(selector+1028)),y=static_cast<std::int16_t>(ld16(selector+1030));
    const int card=(choice%2)*4+choice/2;const auto actor=object+16+card*5360;
    if(x<0||x>=2||y<0||y>=4||ld16(selector+1024)!=4||ld16(selector+1026)!=2||
       !(ld16(selector+1036)&0x100)||(ld16(selector+1038)&0xc040)||!(ld8(selector+choice)&1)||
       static_cast<std::int16_t>(ld16(actor+112))<0||!ld8(actor+13)||ld8(actor+40)!=128)return false;
    return move_menu_selector(c, t, selector, 0x328070, 256, x, y, choice % 2, choice / 2);
}

// A live actor ID must identify a single slot, including across opposing sides.
static std::uint32_t battle_actor_for(std::uint32_t owner, std::uint32_t id) {
    std::uint32_t result = 0;
    for (unsigned slot = 0; slot < 23; ++slot) {
        const auto actor = owner + 0xdfee0 + 35904 * slot;
        if (ld8(actor + 35817) && ld32(actor + 36) == id) {
            if (result) return 0;
            result = actor;
        }
    }
    return result;
}

bool set_battle_pointer_focus(Cpu &c, std::uint32_t continuation,
                              std::uint32_t ring, int ordinal) {
    Thread *t = menu_thread(c, battle_pointer_setter_budget);
    if (!t) return false;
    const auto owner=ld32(0x863dd0), sp=c.r[29].w[0];
    if (continuation!=0x2b9df4 || !menu_owner(owner,0x1b2ba0) ||
        ring!=owner+0xc4e80 || c.r[16].w[0]!=ring || c.r[18].w[0]!=owner ||
        c.r[28].w[0]!=0xa7ea70 || !menu_call_stack(*t,sp,192,128,owner,0x1b2ba0) ||
        ld32(sp+16)!=0x1d0704 || ld32(sp+64)!=0x1cf874 || ld32(sp+120)!=0x1e1214 ||
        ld32(continuation)!=0x0c047a0c || ld32(0x2baa74)!=0x27bdfff0) return false;
    const int count=static_cast<std::int32_t>(ld32(ring+1440));
    const int selected=static_cast<std::int16_t>(ld16(ring+1068));
    if (count<1 || count>10 || ordinal<0 || ordinal>=count || selected<0 || selected>=count ||
        ld16(ring+1064)!=1 || ld16(ring+1066)!=count || ld16(ring+1070)!=0 ||
        (ld16(ring+1076)&0x300)!=0x300 || ld16(ring)!=0 || ld16(ring+2)!=0 ||
        ld16(ring+8)!=100 || ld16(ring+10)!=100 || ld8(ring+12)!=128 || ld8(ring+13)!=1 ||
        ld32(ring+1464)!=ld32(ring+1468) || ld32(ring+1516)!=128 ||
        ld8(ring+40+ordinal)!=3 || ld8(ring+1144+32*ordinal)!=3 || at1_battle_pointer::pad_activity(ld32(0xadea30),ld32(0xadea28))) return false;
    const auto turn=std::uint32_t(at1_battle_initiative::encounter.acting(owner));
    const auto actor = battle_actor_for(owner, turn);
    const auto id=ld16(ring+1444+2*ordinal);
    if (!actor || ld32(actor+32)!=0 || id>9) return false;
    const auto source=0x4a3468u+96u*id;
    auto same_command=[&] {
        return std::uint32_t(at1_battle_initiative::encounter.acting(owner))==turn &&
               ld8(actor+35817) && ld32(actor+36)==turn &&
               ld32(actor+32)==0 && ld8(actor+588+id) && ld8(actor+578+id) &&
               ld16(ring+1444+2*ordinal)==id && ld32(ring+1136+32*ordinal)==source &&
               ld32(0x8909b0+4*id)==source && ld32(0x88e590+4*id)==id &&
               ld8(ring+40+ordinal)==3 && ld8(ring+1144+32*ordinal)==3;
    };
    if (!same_command()) return false;
    struct Code { unsigned address,size; std::uint64_t hash; };
    constexpr Code code[]={
        {0x2baa74,0x34,0x7efbde2726df7918ull},{0x2b9c0c,0x174,0xac4de0b09ab29972ull},
        {0x2ba9e4,0x58,0xa70e58baa6ca8bbaull},{0x11f3d0,0x2c,0x3a9be992f01d4d82ull},
        {0x11f3fc,0x24,0x4631886258d1c0c6ull},{0x11f420,0x120,0x5ce7ad6858f6fe54ull},
        {0x341f68,0x28,0x20267b9a1b49ff56ull},{0x341f90,0x78,0x4a8dd9dd4615a55dull},
        {0x342158,0xa8,0x116375f60e648245ull}};
    for (auto s:code) if (!has_code(s.address) || code_fingerprint(s.address,s.size)!=s.hash) return false;
    // For N<=10, the original selector initialization, phase and per-item
    // layout/rotation cost at most 7302 + 162*N cycles. Maximum stack use
    // is 16 + 128 + 16 + 32 bytes. Keep the generated budget safepoints.
    run_menu_setter(c, t, 0x2baa74, continuation, battle_pointer_setter_budget, g_battle_call, [&] {
        c.r[4].sd[0] = ring;
        c.r[5].sd[0] = ordinal;
    }, [&] {
        if (must_unwind() || ld32(0x863dd0) != owner || ld32(ring+1440) != unsigned(count) ||
            ld16(ring+1068) != ordinal || ld32(ring+1464) != ld32(ring+1468) || !same_command()) return false;
        for (int i=0; i<count; ++i)
            if (ld8(ring+40+i) != ld8(ring+1144+32*i)) return false;
        return true;
    });
    return true;
}

bool set_battle_target_pointer_focus(Cpu &c, std::uint32_t continuation,
                                     std::uint32_t target, int target_id) {
    using namespace at1_battle_targets;
    Thread *t = menu_thread(c);
    if (!t || t->id != g_current || (c.pc & kUnwind) || hw::intc_pending() || hw::dmac_pending()) return false;
    const auto owner=ld32(0x863dd0), sp=c.r[29].w[0];
    if (continuation!=0x1e2704 || !menu_owner(owner,0x1b2ba0) ||
        target!=owner+0xcce70 || c.r[4].w[0]!=target || c.r[20].w[0]!=owner ||
        c.r[31].w[0]!=0x1d14f8 || c.r[28].w[0]!=0xa7ea70 ||
        !t->stack_size || !menu_ram(t->stack,t->stack_size) || !menu_call_stack(*t,sp,16,96,owner,0x1b2ba0) ||
        ld32(sp+40)!=0x1cf874 || ld32(sp+88)!=0x1d12d8 ||
        ld32(continuation)!=0x27bdfff0 || !has_code(continuation) ||
        at1_battle_pointer::pad_activity(ld32(0xadea30),ld32(0xadea28))) return false;
    const auto *plan=encounter.find(target);
    if (!plan || !plan->committed().empty()) return false;
    const auto ids=plan->ordered(Order::ascending_x), horizontal_ids=plan->ordered(Order::descending_z);
    const int count=int(ids.size()), selected=plan->ordinal(Order::ascending_x);
    const int horizontal=plan->ordinal(Order::descending_z);
    if (count<1 || count>8 || horizontal_ids.size()!=ids.size() || selected<0 || selected>=count ||
        horizontal<0 || horizontal>=count || target_id<0 || target_id>32767 ||
        ld16(owner+0x1a8000+6340) || ld16(owner+0x1a8000+6342)) return false;
    const auto turn=std::uint32_t(at1_battle_initiative::encounter.acting(owner)), actor=battle_actor_for(owner, turn);
    if (!actor || turn!=unsigned(plan->actor()) || ld32(actor+32)!=0 || ld16(actor+598) || ld16(actor+606))
        return false;
    int ordinal=-1, horizontal_ordinal=-1;
    for (int i=0;i<count;++i) {
        if (ids[i]<0) return false;
        const auto a=battle_actor_for(owner, static_cast<unsigned>(ids[i]));
        if (!a || ld32(a+32)!=1 || !ld8(a+8) || !ld8(a+35792) ||
            !ld8(a+35793) || ld8(a+35815)) return false;
        for (int j=0;j<i;++j)
            if (ids[i]==ids[j] || horizontal_ids[i]==horizontal_ids[j]) return false;
        if (ids[i]==target_id) ordinal=i;
        if (horizontal_ids[i]==target_id) horizontal_ordinal=i;
    }
    for (int i=0;i<count;++i)
        if (std::find(ids.begin(),ids.begin()+count,horizontal_ids[i])==ids.begin()+count) return false;
    if (ordinal<0 || horizontal_ordinal<0 || ids[selected]!=horizontal_ids[horizontal]) return false;
    encounter.require(target).focus(target_id);
    return true;
}

void retire_replaced_heap() {
    if (g_text_call || g_battle_call || g_recipe_call || g_in_handler ||
        !g_guest_calls.empty() || std::this_thread::get_id() != g_ee_thread)
        throw std::runtime_error("installed restart cannot retire a live guest continuation");
    g_text_attempted = g_text_owned = false;
}

// A dormant/deleted thread cannot own a partial draw. The running EE has
// its current registers in g_cpu until reschedule saves its ThreadContext.
void validate_projected_strips() {
    std::size_t count{};
    for(const auto &[id,t]:g_threads)if(t.status!=kDormant) {
        const auto pc=id==g_current ? g_cpu.pc : t.context.pc;
        if((pc&~kUnwind)!=0x156cecu)continue;
        const auto *regs=id==g_current ? g_cpu.r : t.context.r;
        const auto it=projected_strip::parked.find(unsigned(id));
        if(it==projected_strip::parked.end() || it->second.stack!=ram_address::offset(regs[29].w[0]) ||
           it->second.record!=ram_address::offset(regs[17].w[0]) || it->second.count!=regs[12].w[0])
            throw std::runtime_error("Saved EE STQ registers do not match their sampler and vertices");
        ++count;
    }
    if(count!=projected_strip::parked.size())throw std::runtime_error("Saved projected strip has no EE continuation");
    for(const auto &[key,p]:projected_strip::projections) {
        const auto thread=g_threads.find(int(key.first));
        if(thread==g_threads.end() || thread->second.status==kDormant)
            throw std::runtime_error("Saved effect projection has no live EE owner");
        const auto &t=thread->second;
        const auto pc=int(key.first)==g_current ? g_cpu.pc : t.context.pc;
        const auto *regs=int(key.first)==g_current ? g_cpu.r : t.context.r;
        if(!thread_stack_contains(t,p.stack,p.stack+projected_strip::stack_bytes(p.author)) ||
           !projected_strip::valid_continuation(p,pc,regs))
            throw std::runtime_error("Saved effect projection does not match its EE source frame");
    }
}

void validate_dynamic_blends() {
    for(const auto &[id,p]:dynamic_blend::active) {
        const auto thread=g_threads.find(int(id));
        if(thread==g_threads.end() || thread->second.status==kDormant)
            throw std::runtime_error("Saved dynamic Blend has no live EE thread");
        const auto &t=thread->second;
        const auto *regs=int(id)==g_current ? g_cpu.r : t.context.r;
        const auto pc=(int(id)==g_current ? g_cpu.pc : t.context.pc)&~kUnwind;
        const bool boundary=pc==0x33cac0u ||
            (pc==0x34c158u && regs[31].w[0]==0x33cb6cu);
        if(!boundary || p.stack!=ram_address::offset(regs[29].w[0]) ||
           p.owner!=ram_address::offset(regs[18].w[0]) || p.reference!=regs[22].w[0])
            throw std::runtime_error("Saved EE Blend registers do not match their source owner");
    }
}

void wait_for_game_audio(Cpu &c, GameAudioEvent event) { wait_for_device(c, static_cast<unsigned>(event)); }
void wake_game_audio(GameAudioEvent event) { wake_device(static_cast<unsigned>(event)); }

namespace adapter {
inline void before_reset() {
    if (g_battle_call) throw std::runtime_error("AT1 battle setter incomplete; cold restart required");
    if (g_recipe_call) throw std::runtime_error("AT1 recipe setter incomplete; cold restart required");
    if (g_text_call || g_text_owned) throw std::runtime_error("AT1 text heap requires process cold boot before kernel reset");
}

inline void start_main() { g_ee_thread = {}; }
// A checked heap call must yield at each budget safepoint so the outer loop owns completion.
inline bool requires_dispatch_return() { return g_text_call; }
inline bool advance_wait(Cpu &c) { return advance_cadence_wait(c); }
inline void discard_thread(int id) {
    at1_actor_projection::discard_thread(id);
    at1_effect_graph_cut::discard_thread(id);
    at1_model_collection::discard_thread(id);
    at1_game_cadence::discard_thread(id);
    projected_strip::discard_thread(id);
    dynamic_blend::discard_thread(id);
    at1_event_vm::discard_thread(id);
}

inline void observe_owner(Cpu &c) {
    // system::run calls service(real CPU) before its first dispatch. Pin that
    // actual EE owner, not the caller of boot/start_main_thread (UI may differ).
    if (&c == &g_cpu) {
        if (g_ee_thread == std::thread::id{}) g_ee_thread = std::this_thread::get_id();
        else if (g_ee_thread != std::this_thread::get_id()) {
            if (g_text_owned || g_text_call) { halt("AT1 text EE owner changed"); throw std::runtime_error("AT1 text EE owner changed"); }
            // Keep the first owner pinned: checked allocation will refuse a
            // different thread, without changing disabled-game scheduling.
        }
    }
}

inline bool load_executable(Cpu &c, std::uint32_t path, std::uint32_t argc) {
    return &c == &g_cpu && std::this_thread::get_id() == g_ee_thread &&
           !g_battle_call && !g_recipe_call && request_installed_restart(path, argc);
}

inline bool intercept_syscall(Cpu &c, std::uint32_t pc) {
    if (g_text_call) {
        // Large original malloc requests call newlib _sbrk(3437e0), whose
        // source-pinned EndOfHeap stub only reads this thread's heap limit.
        // Do NOT run the general syscall scheduler/alarms while in this call.
        auto *thread=current();
        if(pc==0x3430c4 && c.pc==0x3430c8 && c.r[3].w[0]==0x3e &&
           c.r[31].w[0]==0x343838 && c.r[28].w[0]==0xa7ea70 &&
           g_in_handler && g_guest_calls.size()==1 &&
           g_guest_calls.back()==0x100388 && thread &&
           thread->heap>=0xd27c70 && thread->heap<=kRamSize &&
           ld32(0x3430c0)==0x2403003e && ld32(0x3430c4)==0x0000000c &&
           ld32(0x3430c8)==0x03e00008 && ld32(0x3430cc)==0 &&
           ld32(0x343830)==0x0c0d0c30 && ld32(0x343834)==0x00448021){
            ret(c,thread->heap); return true;
        }
        std::fprintf(stderr,"[at1-heap-syscall] pc=%08x number=%08x a0=%08x a1=%08x ra=%08x\n",pc,c.r[3].w[0],c.r[4].w[0],c.r[5].w[0],c.r[31].w[0]);
        halt("unexpected syscall during checked AT1 allocator"); throw std::runtime_error("AT1 heap syscall/partial state; cold boot required");
    }
    return false;
}

// SLPS-25604 reads the Japanese console profile. PLAYER chooses translated
// resources separately, without changing the boot program's OSD language.
inline unsigned language() { return 0; }
inline void checkpoint(state::Stream &s, VSyncFlag &vsync, auto &osd, auto &argc, auto &argv) {
    // The checkpoint format has no pending SetVSyncFlag slot.
    if (s.saving() && vsync.flag) throw CheckpointBusy("the EE has a pending VSync flag");
    if (s.loading()) vsync = {};
    s.fields(osd, argc, argv);
}
}
} // namespace ps2::kernel
