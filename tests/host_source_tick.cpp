#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

std::uint64_t g_frames=40;
constexpr std::uint32_t kRamSize=1024;
std::uint8_t g_ram[kRamSize]{};
bool g_state_request=false,g_file_state_request=false;
struct Options {
    std::function<void()> on_vblank;
    bool trace_iop_modules=false;
    std::string frames_dir;
    std::uint64_t max_frames=0,save_state_frame=0;
} g_options;
std::vector<std::uint64_t> host_frames,hardware_frames,latched_frames,cadence_frames;
std::vector<std::string> published;
unsigned scheduled=0;
namespace os {
std::string env(const char *){return {};}
std::FILE *open(const std::string &,const char *){std::abort();}
}
namespace renderer {
std::uint64_t primitives_drawn(){return 0;}
}
namespace crash {enum class Thread {Game};void test_poll(Thread){} }
namespace quick {void frame_check(){} bool vblank_tick(){return false;} }
namespace iop {namespace sio2 {void flush_cards(){} }void vblank(bool){} }
namespace hw {
constexpr int kEventVblankEnd=1,kEventVblank=2;
void vblank_start(){hardware_frames.push_back(g_frames);published.push_back("hardware");}
std::uint64_t graphics_status(){assert(hardware_frames.back()==g_frames);return 0x12340000u+g_frames;}
}
namespace kernel {void on_vblank_start(){} }
namespace at1_game_cadence {
void publish(std::uint64_t status) noexcept {
    assert(status==0x12340000u+g_frames);
    cadence_frames.push_back(g_frames);published.push_back("cadence");
}
}
std::uint64_t now(){return 1000;}
std::uint64_t hblank_cycles(){return 10;}
std::uint64_t frame_cycles(){return 100;}
void schedule(int,std::uint64_t,const std::function<void()> &){++scheduled;}
void report_load(){} void time_frames(){} void apply_presses(){} void track_words(){}
void latch_pads(){latched_frames.push_back(g_frames);published.push_back("input");}
bool frame_capture_requested(std::uint64_t){return false;}
void dump_frame(){std::abort();} void halt(const char *){std::abort();}
/* SOURCE_TICK */

int main(){
    g_options.on_vblank=[] {host_frames.push_back(g_frames);published.push_back("host");};
    vblank();vblank();
    assert((host_frames==std::vector<std::uint64_t>{41,42}));
    assert(hardware_frames==host_frames&&latched_frames==host_frames&&cadence_frames==host_frames);
    assert((published==std::vector<std::string>{"input","host","hardware","cadence","input","host","hardware","cadence"}));
    // No host callback is a supported headless case, not a lost simulation tick.
    g_options.on_vblank={};vblank();
    assert(g_frames==43&&hardware_frames.back()==43&&latched_frames.back()==43&&cadence_frames.back()==43&&host_frames.size()==2);
    // A state-save request is attached to the newly completed tick.
    g_options.save_state_frame=44;vblank();
    assert(g_frames==44&&g_state_request&&g_file_state_request&&scheduled>0);
}
