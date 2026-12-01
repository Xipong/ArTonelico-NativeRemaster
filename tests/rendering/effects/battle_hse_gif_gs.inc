// Controlled cuts around real GS register writes and primitive assembly.
extern std::uint64_t g_writes[128],g_primitives;
extern std::uint32_t g_setup_generation;
unsigned g_carried{};
static bool gpu_on(){return true;}
static bool select_packed_trace();
bool consume_hse_sprite(const ::at1::hse_sprite::Sprite &) { return false; }
namespace scene_fade { bool render() { std::abort(); } }
/* ACTUAL_MATERIAL_BINDING */
std::array<WorldMaterialBinding,2> g_world_material_bindings{};
std::optional<::at1::display_resources::Turn> g_native_display_control;
void load_clut(std::uint64_t){}
void write_source_texture(unsigned,const at1::hud_packets::TextureSource &) {
    throw std::runtime_error("unexpected material lease in HSE register fixture");
}
/* ACTUAL_DRAW_TRACE */
namespace gpu {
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
}
namespace queue {bool active();}
static void write_packed_generic(std::uint32_t,const Reg128&);
