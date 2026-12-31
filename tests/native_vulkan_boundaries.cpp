#include "render/renderer.hpp"
#include "ps2/native_pointer.hpp"
#include "at1_hud_source.hpp"
#include <stdexcept>
#include <functional>
namespace fixture {
std::uint64_t source_frame = 0;
std::uint64_t input_source = 1;
// Optional observer at the real render-to-EE boundary. All other renderer
// fixtures still fail on unexpected live source ACKs.
std::function<void(std::uint64_t,bool,bool,desktop_input::GeometryReceipt)> pointer_presented;
}
namespace ps2 {
std::uint64_t now(){throw std::runtime_error("unexpected scheduler");}
std::uint64_t frame_count(){return fixture::source_frame;}
std::uint64_t scheduled_at(int){throw std::runtime_error("unexpected scheduler");}
void schedule(int,std::uint64_t,std::function<void()>){throw std::runtime_error("unexpected scheduler");}
}
namespace ps2::hw {void intc_raise(unsigned){throw std::runtime_error("unexpected interrupt");}}
#ifndef AT1_NATIVE_VULKAN_WITH_RENDERER
namespace ps2::renderer {
std::uint64_t render_source_frame() noexcept {return fixture::source_frame;}
std::uint64_t input_source_frame() noexcept {return fixture::input_source;}
}
#endif
namespace ps2 {Options g_options;}
#include "render/queue.hpp"
#include "ps2/crash.hpp"
#include "at1_native_ui.hpp"
// Both queue variants omit the host clock from core/runtime/src/os.cpp.
namespace ps2::hitch {double thread_cpu_ms() {return 0;}}
#ifndef AT1_NATIVE_VULKAN_WITH_QUEUE
namespace ps2::renderer::queue {
bool active(){return false;}
void Ring::publish(){throw std::runtime_error("unexpected queue publish");}
Role& role(){throw std::runtime_error("unexpected queue role");}
void Ring::post(Header){throw std::runtime_error("unexpected queue post");}
Ring& render(){throw std::runtime_error("unexpected render queue");}
void wait(std::atomic<unsigned>&,unsigned){throw std::runtime_error("unexpected queue wait");}
void notify(std::atomic<unsigned>&){throw std::runtime_error("unexpected queue notify");}
}
#else
namespace ps2::kernel {void pace_picture(){throw std::runtime_error("unexpected guest picture");}}
#endif
namespace ps2::at1_system_menu {bool rasterize_pc_glyph(char32_t,at1::native_ui::Glyph&){throw std::runtime_error("unexpected native glyph");}}
namespace ps2 {
void native_pointer_presented(std::uint64_t token, bool shown, bool viewport, desktop_input::GeometryReceipt geometry,BattleReceipt) {
    if (fixture::pointer_presented) fixture::pointer_presented(token,shown,viewport,std::move(geometry));
    else if (token) throw std::runtime_error("unexpected live present token");
}
}
namespace ps2::crash {void enter_thread(Thread){}}

namespace ps2 {
unsigned video_options() {return 0;}
}
