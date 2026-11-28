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
bool whole_quad_accept{};
unsigned whole_quad_offers{};
std::array<Vertex,4> whole_quad_vertices{};
bool replace_native_qmap_quad(const State &s,const Vertex (&v)[4],const atlas_dma::Kick *binding,
                              const atlas_dma::Proof &proof) {
    ++whole_quad_offers;
    if(s.count || bool(binding)!=bool(proof.apron) || (binding && s.ctx[(binding->attr>>9)&1].tex0!=binding->tex0))
        std::abort();
    std::copy_n(v,4,whole_quad_vertices.begin());
    return whole_quad_accept;
}
bool draw_native_qmap_kick(const State &state,const Vertex *v,int count,const atlas_dma::Kick *binding,
                            const atlas_dma::quad_kick::Endpoint &endpoint) {
    const auto ordinal=endpoint.ordinal;
    native_atlas_attempts.push_back(ordinal);
    if(count!=3 || ordinal>1 || (binding && state.ctx[(binding->attr>>9)&1].tex0!=binding->tex0) ||
       (state.prim&7)!=4 || binding!=atlas_dma::active ||
       !atlas_dma::quad_kick::active || &endpoint!=&atlas_dma::quad_kick::active->endpoint ||
       !endpoint.part || !endpoint.lifetime || endpoint.source.kind!=scene_source::qmap_quad)std::abort();
    for(unsigned i=0;i<3;++i) if(v[i].x>65535u || v[i].y>65535u || v[i].z>0xffffffu)std::abort();
    if(!ordinal && native_atlas_epoch_cut)atlas_dma::reset_epoch();
    return native_atlas_accept_mask&(1u<<ordinal);
}
bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>) { std::abort(); }
// Not a GPU: record arguments at the actual CPU GS draw boundary.
using Triangle=std::array<std::array<std::uint32_t,10>,3>;
std::vector<Triangle> triangles;
bool hip_recording{};
unsigned hip_commits{};
std::vector<std::array<std::uint64_t,6>> hip_state;
bool floor_accept{};
unsigned floor_offers{};
std::vector<Triangle> floor_shapes;
std::uint64_t floor_alpha{},floor_tex0{};
bool replace_native_field_fan(const State &s,const at1_geometry::Draw &d,bool reflect=false) {
    ++floor_offers;
    const auto ctx=(d.header.prim>>9)&1u;
    floor_alpha=s.ctx[ctx].alpha;floor_tex0=s.ctx[ctx].tex0;
    if(!floor_accept)return false;
    const auto raster=[&](const at1_geometry::Shape &shape) {
        Triangle t{};
        for(unsigned i=0;i<shape.count;++i) {
            const auto &v=shape.vertices[i];
            t[i]={unsigned(v.x*16),unsigned(v.y*16),v.z,unsigned(s.uv)&0x3fffu,
                unsigned(s.uv>>16)&0x3fffu,v.rgba,std::bit_cast<std::uint32_t>(v.q),
                std::bit_cast<std::uint32_t>(v.u),std::bit_cast<std::uint32_t>(v.v),v.fog};
        }
        floor_shapes.push_back(t);
    };
    if(!at1_geometry::shapes(d,raster))std::abort();
    if(reflect) {
        const auto mirror=[&](unsigned i){
            auto p=d.vertices[i];p.x=2*d.vertices[0].x-p.x;return p;
        };
        for(unsigned i=2;i<4;++i)raster({(d.header.prim&~7u)|3u,3,{mirror(0),mirror(i-1),mirror(i)}});
    }
    return true;
}

void draw(const State &s,const Vertex *vertices,int needed) {
    const auto kind=s.prim&7u;
    if(kind==3 && hip_recording) {
        if(needed!=3 || s.count!=3) std::abort();
        hip_state.push_back({s.prmode,s.prmodecont,s.ctx[0].alpha,s.ctx[0].zbuf,s.st,s.rgbaq});
    } else if((kind!=4 && kind!=5) || needed!=3) return;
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
