// Controlled cuts around real GS register writes and primitive assembly.
extern std::uint64_t g_writes[128],g_primitives;
extern std::uint32_t g_setup_generation;
struct Transfer {bool active{};} g_transfer;
unsigned g_carried{};
static bool gpu_on(){return true;}
using Kick=void(*)(State &,const Vertex *);
Kick title_replay=nullptr,fmv_kick=nullptr;
bool g_new_game_replay=false; // native transition route is out of scope for the CPU transport fixture
const at1_new_game_transition::OldBand *g_new_game_band_kick{};
void report_new_game_band(const char *, unsigned) { std::abort(); }
static bool trace_display(){return false;}
void load_clut(std::uint64_t){}
void feed_image(const std::uint8_t*,unsigned){}
void download_source(State&){}
std::uint32_t read_pixel(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t){std::abort();}
/* ACTUAL_DRAW_TRACE */
namespace gpu {
unsigned native_atlas_accept_mask{};
bool native_atlas_epoch_cut{};
std::vector<unsigned> native_atlas_attempts;
bool draw_native_atlas_kick(const State &state,const Vertex *v,int count,const atlas_dma::Kick &binding,
                            const at1_geometry::Shape &shape,const atlas_dma::quad_kick::Endpoint &endpoint) {
    const auto ordinal=endpoint.ordinal;
    native_atlas_attempts.push_back(ordinal);
    const auto ctx=(shape.prim>>9)&1;
    if(count!=3 || shape.count!=3 || ordinal>1 || state.ctx[ctx].tex0!=binding.tex0 ||
       (state.prim&7)!=4 || (shape.prim&7)!=3 || &binding!=atlas_dma::active ||
       !atlas_dma::quad_kick::active || &endpoint!=&atlas_dma::quad_kick::active->endpoint ||
       !endpoint.part || !endpoint.lifetime || endpoint.source.kind!=scene_source::qmap_quad)std::abort();
    for(unsigned i=0;i<3;++i) {
        const auto rgba=unsigned(v[i].r)|(unsigned(v[i].g)<<8)|(unsigned(v[i].b)<<16)|(unsigned(v[i].a)<<24);
        const auto &p=shape.vertices[i];
        if(p.x!=float(v[i].x)/16 || p.y!=float(v[i].y)/16 || p.z!=v[i].z ||
           p.u!=float(v[i].u) || p.v!=float(v[i].v) || p.fog!=v[i].f || p.rgba!=rgba)std::abort();
    }
    if(!ordinal && native_atlas_epoch_cut)atlas_dma::reset_epoch();
    return native_atlas_accept_mask&(1u<<ordinal);
}
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>) { std::abort(); }
// Not a GPU: record arguments at the actual CPU GS draw boundary.
using Triangle=std::array<std::array<std::uint32_t,10>,3>;
std::vector<Triangle> triangles;
void draw(State &s,const Vertex *vertices,int needed) {
    if((s.prim&7u)!=4 || needed!=3)return;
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
