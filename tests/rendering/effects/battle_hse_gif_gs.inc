// Controlled cuts around real GS register writes and primitive assembly.
extern std::uint64_t g_writes[128],g_primitives;
extern std::uint32_t g_setup_generation;
struct Transfer {bool active{};} g_transfer;
unsigned g_carried{};
static bool gpu_on(){return true;}
bool g_title_skip_uploads=false;
const at1_new_game_transition::OldBand *g_new_game_band_kick{};
void report_new_game_band(const char *) { std::abort(); }
std::optional<unsigned> g_native_capture_tile;
static bool select_packed_trace();
bool consume_hse_sprite(const ::at1::hse_sprite::Sprite &) { return false; }
namespace scene_fade { bool render() { std::abort(); } }
static bool trace_display(){return false;}
void load_clut(std::uint64_t){}
void feed_image(const std::uint8_t*,unsigned){}
void download_source(State&){}
std::uint32_t read_pixel(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t){std::abort();}
/* ACTUAL_DRAW_TRACE */
namespace gpu {
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>,bool) { std::abort(); }
// Not a GPU: record arguments at the actual CPU GS draw boundary.
using Triangle=std::array<std::array<std::uint32_t,10>,3>;
std::vector<Triangle> triangles;
void draw(const State &s,const Vertex *vertices,int needed) {
    if(((s.prim&7u)!=4 && (s.prim&7u)!=5) || needed!=3)return;
    Triangle t;
    for(int i=0;i<needed;++i){
        const auto &v=vertices[i];
        t[i]={v.x,v.y,v.z,v.u,v.v,unsigned(v.r)|(unsigned(v.g)<<8)|(unsigned(v.b)<<16)|(unsigned(v.a)<<24),
            std::bit_cast<std::uint32_t>(v.q),std::bit_cast<std::uint32_t>(v.s),std::bit_cast<std::uint32_t>(v.t),v.f};
    }
    triangles.push_back(t);
}
void texflush(){} void image_begin(State&){} void local_copy(State&){}
}
namespace queue {bool active();}
static void write_packed_generic(std::uint32_t,const Reg128&);
