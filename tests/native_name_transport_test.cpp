// Appended to the CPU projection of the real DMA/GIF transport. Only the
// terminal GS writes and GPU acceptance are controlled; the ring is production.
#include "at1_battle_numbers.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_title_backdrop.hpp"
#include "at1_window_ui.hpp"
#include <thread>

namespace ps2::gs {
/* ACTUAL_REQUEST */
std::uint64_t g_native_ui_refused=0;
bool render_new_game(NativeUiRequest&,bool){std::abort();}
bool render_fmv(NativeUiRequest&,bool){std::abort();}
bool render_title(NativeUiRequest&,bool){std::abort();}
bool render_battle_numbers(const at1::battle_numbers::Draw&){std::abort();}
bool render_window_ui(const at1::window_ui::Canvas&){std::abort();}
/* ACTUAL_NATIVE */
}

void speaker_dma(std::uint32_t address, std::uint32_t qwc) {
    ps2::dma_fixture::deliver(2,address,qwc);
}

namespace {
using namespace ps2;
namespace q=gs::queue;
using Bytes=std::vector<std::uint8_t>;
using Writes=decltype(gs::writes);
struct Trace {
    std::vector<q::Type> messages;
    std::vector<Bytes> gif;
    Writes writes;
    std::vector<std::size_t> native_at;
    std::size_t receipt_at{};
};
void verify(bool yes,const char *what){if(!yes)throw std::runtime_error(what);}

Trace run_transport(void (*produce)(bool native,bool right),bool right,bool native) {
    for(auto &p:gif::g_paths)p={};
    for(auto &p:gif::g_scan)p={};
    gif::g_held={};
    gs::g_state={};gs::writes.clear();gs::native_positions.clear();
    gs::native_draws=0;gs::reject_gpu=false;
    Trace trace;
    std::atomic<bool> produced{false};
    std::jthread worker([&]{
        // A producer waiting for a per-ink receipt would deadlock here.
        // The entire admitted request and following GIF must be queue-owned.
        while(!produced.load(std::memory_order_acquire))std::this_thread::yield();
        for(;;) {
            const std::uint8_t *payload;
            q::Header h;
            q::role()=q::Role::Ingress;
            auto &out=q::render();
            if(q::ingress_active())while(q::ingress().peek(h,payload)) {
                switch(h.type) {
                    case q::kGif: gif::transfer_queued(h.arg0,payload,h.arg1,h.bytes);break;
                    case q::kNativeUi: /* ACTUAL_INGRESS_UI */ break;
                    case q::kPresent: out.post(q::kPresent,0,0,nullptr,0);break;
                    default: std::abort();
                }
                q::ingress().pop(h);
            }
            q::role()=q::Role::Render;
            while(out.peek(h,payload)) {
                trace.messages.push_back(static_cast<q::Type>(h.type));
                if(h.type==q::kPresent){out.pop(h);return;}
                switch(h.type) {
                    case q::kGif:
                        trace.gif.emplace_back(payload,payload+h.bytes);
                        gif::render_queued(h.arg0,payload,h.arg1,h.bytes);break;
                    case q::kNativeUi: {
                        using namespace ps2::gs;
                        trace.receipt_at=gs::writes.size();
                        /* ACTUAL_GS_UI */
                        break;
                    }
                    default: std::abort();
                }
                out.pop(h);
            }
            std::this_thread::yield();
        }
    });
    // Hold the batch until the final marker, which is not a real present.
    q::outbox().hold();
    const auto stop_worker=[] {q::post(q::kPresent,0,0,nullptr,0);q::outbox().flush();};
    at1::native_ui::install(nullptr,nullptr);
    try{produce(native,right);}catch(...){stop_worker();produced.store(true,std::memory_order_release);throw;}
    stop_worker();produced.store(true,std::memory_order_release);worker.join();
    trace.writes=gs::writes;trace.native_at=gs::native_positions;
    at1::native_ui::install(nullptr,nullptr);
    return trace;
}
}

void speaker_transport_check(void (*produce)(bool,bool)) {
    q::render().start(1<<20);
    for(bool ingress:{false,true}) {
        if(ingress)q::ingress().start(1<<20);
        for(bool right:{false,true}) {
            const auto compat=run_transport(produce,right,false);
            const auto admitted=run_transport(produce,right,true);
            verify(compat.messages==std::vector{q::kGif,q::kPresent} && compat.native_at.empty(),"compatibility transport topology");
            verify(admitted.messages==std::vector{q::kGif,q::kNativeUi,q::kGif,q::kPresent},
                   "owned native text must remain between preceding and subsequent GIF");
            verify(admitted.native_at==std::vector{admitted.receipt_at} && admitted.receipt_at>0,
                   "queued native text must draw once after the chrome");
            verify(admitted.gif[1].size()==80 &&
                   std::equal(admitted.gif[0].begin(),admitted.gif[0].end(),compat.gif[0].begin()) &&
                   std::equal(admitted.gif[1].rbegin(),admitted.gif[1].rend(),compat.gif[0].rbegin()),
                   "native text changed adjacent chrome/tail bytes");
            std::cout<<"PASS owned asynchronous speaker transport "<<(ingress?"EE→ingress→GS":"EE→GS")
                     <<(right?" right":" left")<<": prefix="<<admitted.gif[0].size()
                     <<" native=1 tail="<<admitted.gif[1].size()<<" without an EE receipt wait\n";
        }
    }
}
