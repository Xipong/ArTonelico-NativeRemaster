#include "render/renderer.hpp"
#include "ps2/native_pointer.hpp"
#include "at1_hud_source.hpp"
#include <stdexcept>
namespace fixture { std::uint64_t source_frame = 0; }
namespace ps2 {
std::uint64_t now(){throw std::runtime_error("unexpected scheduler");}
std::uint64_t frame_count(){return fixture::source_frame;}
std::uint64_t scheduled_at(int){throw std::runtime_error("unexpected scheduler");}
void schedule(int,std::uint64_t,std::function<void()>){throw std::runtime_error("unexpected scheduler");}
}
namespace ps2::hw {void intc_raise(unsigned){throw std::runtime_error("unexpected interrupt");}}
namespace ps2::renderer::queue {bool active(){return false;}}
#ifndef AT1_NATIVE_VULKAN_WITH_RENDERER
namespace ps2::renderer {std::uint64_t input_source_frame() noexcept {return 1;}}
namespace ps2::renderer {
at1::hud_source::TextureSource source_texture(unsigned) {return {};}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned) {return {};}
}
#endif
namespace ps2 {Options g_options;}
#include "render/queue.hpp"
#include "ps2/crash.hpp"
#include "at1_native_ui.hpp"
namespace ps2::renderer::queue {
void Ring::publish(){throw std::runtime_error("unexpected queue publish");}
Role& role(){throw std::runtime_error("unexpected queue role");}
void post(Type,unsigned,unsigned,const void*,unsigned){throw std::runtime_error("unexpected queue post");}
void post_boundary(Type,unsigned,unsigned,const void*,unsigned){throw std::runtime_error("unexpected queue boundary");}
Ring& render(){throw std::runtime_error("unexpected render queue");}
void wait(std::atomic<unsigned>&,unsigned){throw std::runtime_error("unexpected queue wait");}
void notify(std::atomic<unsigned>&){throw std::runtime_error("unexpected queue notify");}
}
namespace ps2::at1_system_menu {bool rasterize_pc_glyph(char32_t,at1::native_ui::Glyph&){throw std::runtime_error("unexpected native glyph");}}
namespace ps2 {void native_pointer_presented(std::uint64_t token,bool){if(token)throw std::runtime_error("unexpected live present token");}}
namespace ps2 {void native_pointer_presented(std::uint64_t token,bool success,bool){native_pointer_presented(token,success);}}
namespace ps2 {
void native_pointer_presented(std::uint64_t frame, bool success, bool viewport, const ::at1::dialogue_scene::Receipt &) {
    native_pointer_presented(frame,success,viewport);
}
void native_pointer_presented(std::uint64_t frame, bool success, bool viewport, const ::at1::dialogue_scene::Receipt &side,
                              desktop_input::GeometryReceipt) {
    native_pointer_presented(frame,success,viewport,side);
}
}
namespace ps2::crash {void enter_thread(Thread){}}

namespace ps2 {
unsigned video_options() {return 0;}
namespace hitch {double thread_cpu_ms() {return 0;}}
}
