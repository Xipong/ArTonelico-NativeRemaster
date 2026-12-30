#include "internal.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_effect_depth.hpp"
#include "at1_effect_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace ps2::renderer::source {

bool valid_screen_vertex(const screen_source::Vertex &v) {
    return std::isfinite(v.s) && std::isfinite(v.t) && std::isfinite(v.q);
}
bool valid_screen(const screen_source::Draw &draw) {
    using T=scene_source::WorldTopology;
    if(draw.context>=2 || draw.count>draw.vertices.size())return false;
    if(draw.material_only && !draw.count) {
        if(draw.canvas || draw.caption || draw.paint || draw.linear_cell || draw.raster_band)return false;
    } else {
        const auto primitives=ps2::mesh::primitive_count(draw.topology,draw.count);
        if(!primitives || (draw.topology==T::rectangle && primitives!=1))return false;
    }
    if(draw.raster_band) {
        const auto width=::at1::backdrop::texture_width(draw.texture.tex0);
        using Grid=::at1::display_resources::RasterGrid;
        const auto grid=draw.raster_band.grid;
        if(!width || (grid!=Grid::guest && grid!=Grid::physical) ||
           ((grid==Grid::physical || draw.raster_band.padding) && width!=::at1::backdrop::band_view_width) ||
           !draw.raster_band.valid() || !draw.textured || draw.texture || draw.texture.palette ||
           !draw.fixed_uv || draw.topology!=T::rectangle || draw.material_only || draw.canvas || draw.caption || draw.paint ||
           draw.sample_u[0] || draw.sample_u[1] || draw.sample_v[0] || draw.sample_v[1] || draw.linear_cell)return false;
    } else if(draw.textured && !at1::hud_source::valid(draw.texture))return false;
    const auto [first_u,past_u]=draw.sample_u;
    const auto [first_v,past_v]=draw.sample_v;
    if(first_u || past_u || first_v || past_v) {
        const bool quad=draw.topology==T::strip && draw.count==4 && past_v;
        if(!draw.textured || !draw.texture.image || !draw.fixed_uv || draw.canvas || draw.caption || draw.paint ||
           (!quad && draw.topology!=T::rectangle) || first_u>=past_u ||
           ((first_v || past_v) ? first_v>=past_v : std::min(draw.vertices[0].v,draw.vertices[1].v)<8))return false;
    }
    if(draw.linear_cell) {
        const auto [left,top,right,bottom]=*draw.linear_cell;
        if(!draw.textured || !draw.texture.image || !draw.fixed_uv || draw.canvas || draw.caption || draw.paint || first_u || past_u ||
           draw.topology!=T::rectangle || left>right || top>bottom || right>1023 || bottom>1023 ||
           draw.vertices[0].u<8 || draw.vertices[0].v<8 || draw.vertices[1].u<8 || draw.vertices[1].v<8)return false;
    }
    if(draw.caption) {
        const auto &paint=*draw.caption;
        const auto &image=paint.image;
        const auto [x,y,width,height]=paint.rect;
        if(!draw.textured || !draw.texture.image || !draw.fixed_uv || draw.topology!=T::rectangle ||
           draw.canvas || draw.paint || draw.linear_cell || !paint.original || !image || image->format!=4 ||
           !width || !height || !image->width || !image->height ||
           x>1024 || y>1024 || width>1024-x || height>1024-y ||
           image->width%width || image->height%height ||
           image->blocks.size()!=std::uint64_t(image->width)*image->height ||
           draw.vertices[0].u!=x*16+8 || draw.vertices[0].v!=y*16+8 ||
           draw.vertices[1].u!=(x+width)*16+8 || draw.vertices[1].v!=(y+height)*16+8)return false;
    }
    if(draw.paint) {
        const auto &paint=*draw.paint;
        const auto &texture=paint.texture;
        if(!draw.textured || draw.canvas ||
           !at1::hud_source::valid(texture) || texture.palette || texture.surface ||
           !(texture.image.object&at1_tim2_transfer::kNativeSourceBit) || ((texture.tex0>>20)&63u))return false;
        if (paint.projective_uv) {
            const auto &uv=*paint.projective_uv;
            if (draw.fixed_uv || draw.topology!=T::strip || paint.bounds ||
                !(uv.scale_s>0.f && uv.scale_t>0.f) ||
                !std::isfinite(uv.scale_s) || !std::isfinite(uv.scale_t) ||
                !std::isfinite(uv.offset_s) || !std::isfinite(uv.offset_t)) return false;
        } else {
            const auto &uv=paint.uv;
            if (!draw.fixed_uv || draw.topology!=T::rectangle ||
                uv[0]>=uv[2] || uv[2]>0x3fff || uv[1]>=uv[3] || uv[3]>0x3fff)return false;
        }
        if(paint.bounds) {
            const auto &xy=*paint.bounds;
            if(xy[0]>=xy[2] || xy[2]>0xffff || xy[1]>=xy[3] || xy[3]>0xffff)return false;
        }
    }
    return std::ranges::all_of(std::span(draw.vertices).first(draw.count),valid_screen_vertex) &&
        (!draw.canvas || at1::native_ui::valid(*draw.canvas));
}

bool valid_screen_run(const screen_source::TriangleRun &run) {
    auto &draw=run.draw;
    if(draw.topology!=scene_source::WorldTopology::triangles || draw.material_only || draw.hud || draw.canvas || draw.caption ||
       draw.paint || draw.linear_cell || draw.raster_band || !valid_screen(draw))return false;
    if(run.topology==screen_source::TriangleRun::Topology::depth)return run.depth_mesh && !run.suppressed.any() &&
        run.vertices.empty() && run.grid.empty() && run.indices.empty() &&
        run.first_face<screen_source::DepthMesh::faces && run.face_count &&
        run.face_count<=screen_source::DepthMesh::faces-run.first_face;
    if(run.depth_mesh || run.first_face || run.face_count)return false;
    if(run.topology==screen_source::TriangleRun::Topology::indexed) {
        if(!run.grid.empty())return false;
        if(run.indices.empty() || run.indices.size()>screen_source::TriangleRun::max_triangles ||
           run.vertices.size()>256 || run.suppressed.any() ||
           !std::ranges::all_of(run.vertices,valid_screen_vertex))return false;
        return std::ranges::all_of(run.indices,[&](const auto &face) {
            return std::ranges::all_of(face,[&](auto i){return i<run.vertices.size();});
        });
    }
    const bool grid=!run.grid.empty();
    if(grid && (run.topology!=screen_source::TriangleRun::Topology::strip ||
                !run.vertices.empty() || run.suppressed.any()))return false;
    const auto n=grid ? run.grid.size() : run.vertices.size();
    if(!run.indices.empty() || n<2 || n>screen_source::TriangleRun::max_triangles+2)return false;
    for(std::size_t i=0;i<n;++i) {
        if(grid) {
            const auto &p=run.grid[i];
            if(std::isfinite(p.s) && std::isfinite(p.t) && std::isfinite(p.q))continue;
        } else if(valid_screen_vertex(run.vertices[i]))continue;
        // ADC can leave an authored strip vertex unused. Inspect only the
        // three triangles which could have referenced this vertex.
        if(run.topology!=screen_source::TriangleRun::Topology::strip ||
           (i+2<n && !run.suppresses(i)) || (i && i+1<n && !run.suppresses(i-1)) ||
           (i>=2 && !run.suppresses(i-2)))return false;
    }
    return true;
}


scene_source::WorldMaterial screen_material(const screen_source::Primitive &draw,const std::shared_ptr<const void> &lease) {
    scene_source::WorldMaterial material;
    material.values=draw.material;
    material.image_source=draw.texture.image;
    material.palette_source=draw.texture.palette;
    material.surface_source=draw.texture.surface;material.surface_lease=lease;
    if(draw.textured) {
        // A completed Screen draw selects TEX0 in its primitive context,
        // independently of the context previously selected by a material setter.
        auto &context=material.values.contexts[draw.context];
        context.fields|=scene_source::WorldMaterialContext::texture;
        context.texture_mask=~std::uint64_t{};
        context.texture_value=draw.texture.tex0;
        context.replaces_image=true;
    }
    return material;
}

void apply_screen_material(const screen_source::Draw &draw) {
    apply_world_material(screen_material(draw,draw.surface_lease));
}

State screen_draw_state(const screen_source::Draw &draw) {
    State state{g_state};
    state.prim=std::uint64_t(draw.topology) | (draw.smooth?8u:0u) | (draw.textured?16u:0u) |
        (draw.fog?32u:0u) | (draw.blend?64u:0u) | (draw.antialias?128u:0u) |
        (draw.fixed_uv?256u:0u) | (draw.context<<9);
    return state;
}

Vertex screen_vertex(const screen_source::Vertex &v) {
    return {v.x,v.y,v.z,std::uint8_t(v.rgba),std::uint8_t(v.rgba>>8),
        std::uint8_t(v.rgba>>16),std::uint8_t(v.rgba>>24),v.q,v.s,v.t,v.u,v.v,v.fog};
}

Delivery consume_screen_run(const screen_source::TriangleRun &run,std::size_t &next,
                            SourceDeadline deadline,bool raster) {
    if(!next)apply_screen_material(run.draw);
    if(!raster)return Delivery::delivered;
    const at1::hud_source::Scope hud(nullptr);
    const auto state=screen_draw_state(run.draw);
    if(run.depth_mesh) {
        const auto &mesh=*run.depth_mesh;
        const auto &order=mesh.draw_order();
        return draw_members(run.face_count,next,deadline,[&](auto i) {
            const auto &face=mesh.topology()[order[run.first_face+i]];
            const auto &points=mesh.vertices();
            const std::array vertices{screen_vertex(points[face.points[0]].vertex()),screen_vertex(points[face.points[1]].vertex()),
                                      screen_vertex(points[face.points[2]].vertex())};
            gpu::draw(state,vertices.data(),3,run.draw.texture);
            ++g_primitives;
        });
    }
    if(run.topology==screen_source::TriangleRun::Topology::indexed) {
        return draw_members(run.indices.size(),next,deadline,[&](auto i) {
            const auto &face=run.indices[i];
            const std::array vertices{screen_vertex(run.vertices[face[0]]),screen_vertex(run.vertices[face[1]]),
                                      screen_vertex(run.vertices[face[2]])};
            gpu::draw(state,vertices.data(),3,run.draw.texture);
            ++g_primitives;
        });
    }
    using T=scene_source::WorldTopology;
    const auto topology=run.topology==screen_source::TriangleRun::Topology::strip ? T::strip : T::fan;
    const auto assemble=[&](std::size_t count,const auto &vertex) {
        if(count==2)return Delivery::delivered;
        const auto seed=ps2::mesh::triangle_indices(topology,unsigned(next));
        auto first=vertex(seed[0]);
        auto second=vertex(seed[1]);
        return draw_members(count-2,next,deadline,[&](auto i) {
            const auto last=vertex(i+2);
            if(!run.suppresses(i)) {
                const bool swap=ps2::mesh::reverse_winding(topology,unsigned(i));
                const std::array vertices{swap ? second : first,swap ? first : second,last};
                gpu::draw(state,vertices.data(),3,run.draw.texture);
                ++g_primitives;
            }
            ps2::mesh::advance_triangle(topology,first,second,last);
        });
    };
    if(!run.grid.empty())return assemble(run.grid.size(),[&](auto i) {
        return screen_vertex(run.grid[i].vertex(run.grid_tint));
    });
    return assemble(run.vertices.size(),[&](auto i){return screen_vertex(run.vertices[i]);});
}

void draw_screen(const screen_source::Draw &draw, bool raster) {
    // The source author already completed each shape. No GS vertex queue or
    // command parser participates in this path, including diagnostic draws.
    apply_screen_material(draw);
    const auto &destination=g_state.ctx[draw.context];
    if(raster && !draw.material_only && (!draw.effect_alternative ||
       !draw.effect_alternative->replaces({destination.native_color,destination.native_depth})))
        draw_screen_vertices(draw,std::span(draw.vertices).first(draw.count));
}

void draw_screen_vertices(const screen_source::Draw &draw,std::span<const screen_source::Vertex> source_vertices) {
    const at1::hud_source::Scope hud(draw.hud ? &*draw.hud : nullptr);
    if(draw.canvas) {
        const char *reason=nullptr;
        const auto &canvas=*draw.canvas;
        if(!gpu::draw_native_ui(gpu::canvas_target(g_state.ctx[0]),canvas,&reason))
            throw std::runtime_error(std::string("source screen canvas refused: ")+(reason?reason:"native renderer")+
                " (x="+std::to_string(canvas.x)+", y="+std::to_string(canvas.y)+
                ", width="+std::to_string(canvas.width)+", height="+std::to_string(canvas.height)+")");
        ++g_primitives;
        return;
    }
    auto state=screen_draw_state(draw);
    if(draw.linear_cell) {
        const auto [left,top,right,bottom]=*draw.linear_cell;
        auto &c=state.ctx[draw.context];
        c.tex1=0x60; // linear magnification and minification at level zero
        c.clamp=0xau | (std::uint64_t(left)<<4) | (std::uint64_t(right)<<14) |
            (std::uint64_t(top)<<24) | (std::uint64_t(bottom)<<34);
    }
    std::array<Vertex,4> vertices;
    for(unsigned i=0;i<draw.count;++i) {
        vertices[i]=screen_vertex(source_vertices[i]);
        if (draw.linear_cell) {
            // Fixed UVs name integer GS samples. Use the cell edges with
            // centered drawable samples, then clamp every linear tap to the cell.
            vertices[i].u-=8;
            vertices[i].v-=8;
        }
    }
    // Unknown-camera projectors still retain their source geometry, but an
    // immutable endpoint needs no sampled vertices or temporal GPU admission.
    const auto effect=!draw.paint && draw.effect_geometry &&
        (draw.effect_geometry->slide || draw.effect_geometry->camera || draw.effect_geometry->curve || draw.effect_geometry->updates)
        ? draw.effect_geometry : nullptr;
    const auto emit=[&](const Vertex *v,unsigned count,std::array<std::uint8_t,3> effect_vertices=std::array<std::uint8_t,3>{0,1,2}) {
        const auto [first_u,past_u]=draw.sample_u;
        const auto [first_v,past_v]=draw.sample_v;
        const auto bounds=std::uint64_t(first_u)|(std::uint64_t(past_u)<<16)|
                          (std::uint64_t(first_v)<<32)|(std::uint64_t(past_v)<<48);
        if(draw.raster_band.pending) {
            auto texture=draw.texture;
            if(auto band=resolve_backdrop_band(draw.raster_band)) {
                band.tiles.reset(); // The ordered IMAGE already owns the logical descriptor.
                gpu::draw_raster_band(state,v,band);
            } else {
                texture.image={::at1::backdrop::descriptor,0,0};
                gpu::draw(state,v,int(count),texture,0);
            }
        } else if(draw.raster_band) gpu::draw_raster_band(state,v,draw.raster_band);
        else gpu::draw(state,v,int(count),draw.paint ? draw.paint->texture : draw.texture,
                       bounds,draw.caption ? &*draw.caption : nullptr,
                       draw.projection,effect,effect_vertices);
        ++g_primitives;
    };
    if(draw.paint) {
        const auto &paint=*draw.paint;
        auto &context=state.ctx[draw.context];
        context.tex0=paint.texture.tex0;
        context.clamp=5; // clamp to the authored level-zero image
        const auto linear=context.tex1&(1u<<5);
        context.tex1=linear|(linear<<1);
        if (paint.projective_uv) {
            const auto &uv=*paint.projective_uv;
            // Apply the crop in homogeneous coordinates so a tilted strip
            // retains the source's perspective, fog and depth interpolation.
            for (unsigned i=0;i<draw.count;++i) {
                auto &vertex=vertices[i];
                vertex.s=vertex.s*uv.scale_s+vertex.q*uv.offset_s;
                vertex.t=vertex.t*uv.scale_t+vertex.q*uv.offset_t;
            }
            for (unsigned i=2;i<draw.count;++i) emit(vertices.data()+i-2,3);
            return;
        }
        if (paint.bounds) {
            const auto &xy=*paint.bounds;
            vertices[0].x=xy[0];vertices[0].y=xy[1];
            vertices[1].x=xy[2];vertices[1].y=xy[3];
        }
        vertices[0].u=paint.uv[0];vertices[0].v=paint.uv[1];
        vertices[1].u=paint.uv[2];vertices[1].v=paint.uv[3];
        emit(vertices.data(),2);
        return;
    }
    using T=scene_source::WorldTopology;
    switch(draw.topology) {
    case T::points:
        for(unsigned i=0;i<draw.count;++i)emit(vertices.data()+i,1,{std::uint8_t(i),0,0});
        break;
    case T::lines:
        for(unsigned i=0;i<draw.count;i+=2)emit(vertices.data()+i,2,{std::uint8_t(i),std::uint8_t(i+1),0});
        break;
    case T::line_strip:
        for(unsigned i=1;i<draw.count;++i)emit(vertices.data()+i-1,2,{std::uint8_t(i-1),std::uint8_t(i),0});
        break;
    case T::strip: case T::fan:
        for(unsigned i=0;i+2<draw.count;++i) {
            const auto [a,b,c]=ps2::mesh::triangle_indices(draw.topology,i);
            const std::array indices{std::uint8_t(a),std::uint8_t(b),std::uint8_t(c)};
            if(a+1==b)emit(vertices.data()+a,3,indices);
            else {
                const std::array<Vertex,3> triangle{vertices[a],vertices[b],vertices[c]};
                emit(triangle.data(),3,indices);
            }
        }
        break;
    case T::triangles: case T::rectangle:emit(vertices.data(),draw.count);break;
    case T::reserved:throw std::runtime_error("Invalid screen topology");
    }
}

} // namespace ps2::renderer::source

namespace ps2::renderer {
using namespace source;

void render_screen(const screen_source::Draw &draw) {
    if(!valid_screen(draw))throw std::logic_error("invalid completed native screen draw");
    draw_screen(draw);
}

bool render_screen(const screen_source::TriangleRun &run) {
    if(!valid_screen_run(run))return false;
    std::size_t next=0;
    return consume_screen_run(run,next,SourceDeadline::max(),true)==Delivery::delivered;
}

} // namespace ps2::renderer
