// Screen primitive admission, projection and ordered source batches.
#include "source.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

bool decodable_of(const std::uint32_t *s) {
    if (!(s[0] & 2u)) return true;
    const std::uint32_t tw = s[15] & 0xFFu, th = s[15] >> 8, mu = (s[7] >> 24) & 3u, mv = (s[7] >> 26) & 3u;
    const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
    return inside(mu, s[18], tw) && inside(mv, s[19], th);
}

void scene_refuse(const char *reason) {
    if (SC.target().gen) SC.target().gen->dialogue_paint={};
    scene_party.discard_unfinished_picture();
    scene_portrait_discard(PortraitDiscard::Current); // separately owned pictures survive a current-target refusal
    SC.target().valid = false;
    SC.target().wide_clear = false;
    SC.reason = reason;
}

unsigned scene_static_sprite_scale(const std::uint32_t *s,const ScenePrimitive &r,bool replacement,
                                   std::array<std::uint32_t,2> &bounds) {
    if(r.effect || replacement || !(r.provenance&hw::kSceneStaticSprite))return 0;
    return native_sprite_sampling::unit_texel_centers(s,r,bounds) ? 1u :
        native_sprite_sampling::doubled_point_texel_centers(s,r,bounds) ? 2u : 0u;
}

bool scene_line_channel(unsigned a, unsigned b, unsigned k, unsigned steps, unsigned &value) {
    const float t=steps ? float(k)/float(steps) : 0.0f;
    const float delta=float(b)-float(a);
    const auto split=[&](float u) { volatile float product=delta*u; return float(a)+product; };
    value=static_cast<unsigned>(split(t));
    return true;
}

bool scene_discrete_shape_ok(const std::uint32_t *,const ScenePrimitive &r) {
    if (r.kind()!=ScenePrimitive::Kind::line) return true;
    const auto &line=r.line();
    const float x0=line.first[0],y0=line.first[1],dx=line.last[0]-x0,dy=line.last[1]-y0;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(dx) || !std::isfinite(dy) ||
        std::abs(x0)>8192 || std::abs(y0)>8192 || std::abs(dx)>8192 || std::abs(dy)>8192 ||
        line.steps!=static_cast<unsigned>(std::max(std::abs(dx),std::abs(dy))) || line.steps>8192 ||
        !std::isfinite(r.depth_delta[0])) return false;
    for (unsigned i=0;i<2;++i) for (const auto value:r.stq[i]) if (!std::isfinite(value)) return false;
    return true;
}

void scene_discrete_shape_vertices(const ScenePrimitive &r,std::uint32_t si,bool raw_depth) {
    const auto *line=std::get_if<ScenePrimitive::Line>(&r.geometry);
    const auto *point=std::get_if<ScenePrimitive::Point>(&r.geometry);
    if (!line && !point) return;
    const auto *setup=LV.setups.data()+std::size_t(si&0x3fffffffu)*kHwSetup;
    const auto clip_x=setup[10],clip_y=setup[11];
    const auto count=line ? std::max(line->steps,1u) : 1u;
    float previous_x=INFINITY,previous_y=INFINITY;
    for (unsigned k=0;k<count;++k) {
        const float t=line && line->steps ? float(k)/float(line->steps) : 0.0f;
        const float x=line ? std::round(line->first[0]+(line->last[0]-line->first[0])*t) : float(point->position[0]);
        const float y=line ? std::round(line->first[1]+(line->last[1]-line->first[1])*t) : float(point->position[1]);
        // Clip discrete source cells before projection; a wider native view
        // must not resurrect steps rejected by the source scissor.
        if (x<float(clip_x&65535u) || x>float(clip_x>>16) ||
            y<float(clip_y&65535u) || y>float(clip_y>>16)) continue;
        if (x==previous_x && y==previous_y) continue;
        previous_x=x;previous_y=y;
        const double dz=line ? std::floor(r.depth_delta[0]*t) : 0.0;
        const double z=std::clamp(double(r.depth)+dz,0.0,double(UINT32_MAX));
        const auto v=[&](float vx,float vy) {
            corner(LV.vertices,vx,vy,z,r.rgba[0],r.stq[0][0],r.stq[0][1],r.stq[0][2],float(r.fog[0]),si);
            if (raw_depth) LV.vertices.back().z=static_cast<float>(dz);
            if (line) {
                auto &out=LV.vertices.back();
                unsigned packed=0,channel;
                for (unsigned shift=0;shift<32;shift+=8) {
                    scene_line_channel((r.rgba[0]>>shift)&255u,(r.rgba[1]>>shift)&255u,k,line->steps,channel);
                    packed|=channel<<shift;
                }
                out.r=float(packed&255u);out.g=float((packed>>8)&255u);
                out.b=float((packed>>16)&255u);out.a=float(packed>>24);
                out.s=r.stq[0][0]*(1-t)+r.stq[1][0]*t;
                out.t=r.stq[0][1]*(1-t)+r.stq[1][1]*t;
                out.q=r.stq[0][2]*(1-t)+r.stq[1][2]*t;
                scene_line_channel(r.fog[0],r.fog[1],k,line->steps,channel);
                out.fog=float(channel);
            }
        };
        v(x,y);v(x+1,y);v(x,y+1);v(x+1,y);v(x+1,y+1);v(x,y+1);
    }
}

void scene_shape_vertices(const ScenePrimitive &r,std::uint32_t si,bool raw_depth) {
    if (const auto *triangle=std::get_if<ScenePrimitive::Triangle>(&r.geometry)) {
        for (unsigned k=0;k<3;++k) {
            const double dz=k ? r.depth_delta[k-1] : 0.0;
            const auto &xy=triangle->points[k];
            const auto &uv=r.stq[k];
            corner(LV.vertices,xy[0],xy[1],r.depth+dz,r.rgba[k],uv[0],uv[1],uv[2],float(r.fog[k]),si);
            if (raw_depth) LV.vertices.back().z=static_cast<float>(dz);
        }
    } else {
        const auto &rectangle=r.rectangle();
        const float x0=rectangle.origin[0],y0=rectangle.origin[1],x1=x0+rectangle.extent[0],y1=y0+rectangle.extent[1];
        const float s0=r.stq[0][0],t0=r.stq[0][1],s1=r.stq[1][0],t1=r.stq[1][1],q=r.stq[1][2],fog=float(r.fog[1]);
        const auto v=[&](float x,float y,float s,float t) {
            corner(LV.vertices,x,y,r.depth,r.rgba[1],s,t,q,fog,si);
            if (raw_depth) LV.vertices.back().z=0;
        };
        v(x0,y0,s0,t0);v(x1,y0,s1,t0);v(x0,y1,s0,t1);
        v(x1,y0,s1,t0);v(x1,y1,s1,t1);v(x0,y1,s0,t1);
    }
}

bool scene_replacement_payload(const SceneReplacement &replacement) {
    const auto &h=replacement.descriptor;
    const auto &image=*replacement.image;
    const auto format=h[6]&~256u;
    if(h[0]!=image.width || h[1]!=image.height ||
       h[6]!=::at1::hd::art_descriptor_format(image.art_profile,image.format))return false;
    if(format<1 || format>5 || !h[0] || !h[1] ||
       h[0]>8192 || h[1]>8192 || !h[4] || !h[5] ||
       h[0]%h[4] || h[1]%h[5] || h[2]>2047 || h[3]>2047)return false;
    const std::uint64_t words=format>=4 ? std::uint64_t(h[0])*h[1] :
        std::uint64_t((h[0]+3)/4)*((h[1]+3)/4)*(format==1 ? 2 : 4);
    return words==image.blocks.size();
}

Gen *scene_native_source(const std::uint32_t *s, bool replacement,std::uint64_t resource) {
    if(!resource || replacement || !(s[0]&2u) || (s[14]!=0 && s[14]!=1 && s[14]!=2 && s[14]!=0x0au &&
       s[14]!=0x30u && s[14]!=0x31u && s[14]!=0x32u && s[14]!=0x3au)) return nullptr;
    if(!saved_colors.empty())admit_saved_color(resource);
    const auto matches=[&](std::uint32_t psm,Gen *g) {
        const auto texture_psm=s[SceneRasterState::texture_psm];
        // CT16/CT16S differ in guest storage layout. A named native
        // attachment already contains decoded RGBA5551 samples.
        const bool rgba5551=(psm==PSMCT16 || psm==PSMCT16S) &&
            (texture_psm==PSMCT16 || texture_psm==PSMCT16S);
        const bool format=psm==texture_psm || rgba5551 ||
            ((psm&~1u)==(texture_psm&~1u) && (psm&15u)<=1u);
        return g && g->color && format &&
            g->color_resource==resource;
    };
    if(const auto *bank=surface_target(resource); bank && matches(bank->gen->surface_layout.color_format,bank->gen.get()))
        return demand_chart(*bank->gen);
    return nullptr;
}

bool scene_surface_only_source(const std::uint32_t *s,const ScenePrimitive &r,
                               const Gen &source,bool mip_selection,
                               const std::array<std::uint32_t,2> *cells,std::uint32_t *copy_rect) {
    // Convex FST sprite coordinates stay inside this resource at every
    // covered sample. Leave views that can wrap/LOD into another object with
    // their still-addressed author. No page footprint is needed for this proof.
    if(r.effect || mip_selection || unsigned(r.kind())!=1 || (s[0]&(2u|16u))!=(2u|16u))return false;
    const auto linear=(s[0]&16384u)!=0;
    const double logical[]{double(source.logical_w),double(source.logical_h)};
    const double pixels[]{double(source.w)*source.x_scale,double(source.h)};
    for(unsigned axis=0;axis<2;++axis) {
        const auto power=(s[15]>>(8*axis))&255u,mode=(s[7]>>(24+2*axis))&3u;
        if(power>11 || mode>1 || pixels[axis]<=0)return false;
        const auto limit=std::min(logical[axis],double(1u<<power));
        const double a=r.stq[0][axis]/16.,b=r.stq[1][axis]/16.;
        const auto margin=linear ? std::max(.5,2.*logical[axis]/pixels[axis]) : .5;
        if(cells) {
            if(double((*cells)[axis]>>16)>=limit)return false;
        } else if(!std::isfinite(a) || !std::isfinite(b) ||
                  std::min(a,b)<margin || std::max(a,b)>limit-margin)return false;
    }
    if(copy_rect) for(unsigned axis=0;axis<2;++axis) {
        // The source view keeps absolute physical coordinates. Enclose both
        // corrected UV edges and the neighbouring physical bilinear taps.
        const auto extent=axis ? source.h : source.w;
        const auto origin=.5*(extent-pixels[axis]);
        const auto scale=pixels[axis]/logical[axis];
        const double a=r.stq[0][axis]/16.,b=r.stq[1][axis]/16.;
        const auto low=std::min(a,b)-1.,high=std::max(a,b)+1.;
        const auto limit=std::min(logical[axis],double(1u<<((s[15]>>(8*axis))&255u)));
        // A repeat at either edge can reference the other end of this axis.
        if(low*scale<2. || (limit-high)*scale<2.)continue;
        const auto first=std::clamp(int(std::floor(origin+low*scale))-2,0,extent-1);
        const auto end=std::clamp(int(std::ceil(origin+high*scale))+2,first+1,extent);
        copy_rect[axis]=first;
        copy_rect[axis+2]=end-first;
    }
    return true;
}

bool scene_sprite_destination(const ScenePrimitive &r, bool full_surface,
                              const std::uint32_t (&sc)[4], std::uint32_t (&dst)[4], float portrait_dx) {
    for (unsigned axis = 0; axis < 2; ++axis) {
        const double first=r.rectangle().origin[axis],last=first+double(r.rectangle().extent[axis]);
        if(!std::isfinite(first)||!std::isfinite(last)) return false;
        double lo = std::floor(std::min(first,last));
        double hi = std::ceil(std::max(first,last));
        if (!axis && !full_surface) {
            lo = ::at1::camera::project_x(lo,SC.chart().logical_w,SC.chart().x_scale) + portrait_dx;
            hi = ::at1::camera::project_x(hi,SC.chart().logical_w,SC.chart().x_scale) + portrait_dx;
        }
        const auto logical = axis ? SC.chart().logical_h : SC.chart().logical_w;
        const auto physical = axis ? SC.chart().height : SC.chart().width;
        const auto span=at1::ui_coordinates::source::projected_span(lo,hi,logical,physical,
            sc[axis],sc[axis]+sc[axis+2],1);
        if(!span)return false; // fully clipped: no snapshot or feedback draw
        dst[axis]=span->left;
        dst[axis+2]=span->width;
    }
    return true;
}

bool scene_primitive_destination(const ScenePrimitive &r,bool full_surface,
                                 const std::uint32_t (&sc)[4],std::uint32_t (&dst)[4]) {
    const auto kind=unsigned(r.kind());
    if (kind==1) return scene_sprite_destination(r,full_surface,sc,dst,0);
    for(unsigned axis=0;axis<2;++axis) {
        double lo=0,hi=0;
        if(kind==0) {
            lo=std::min({double(r.triangle().points[0][axis]),double(r.triangle().points[1][axis]),double(r.triangle().points[2][axis])});
            hi=std::max({double(r.triangle().points[0][axis]),double(r.triangle().points[1][axis]),double(r.triangle().points[2][axis])});
        } else if(kind==2) {
            lo=std::floor(std::min(double(r.line().first[axis]),double(r.line().last[axis]))-0.5);
            hi=std::ceil(std::max(double(r.line().first[axis]),double(r.line().last[axis]))+1.5);
        } else { lo=r.point().position[axis];hi=lo+1; }
        if(!std::isfinite(lo)||!std::isfinite(hi)) return false;
        if(!axis && !full_surface) {
            lo=::at1::camera::project_x(lo,SC.chart().logical_w,SC.chart().x_scale);
            hi=::at1::camera::project_x(hi,SC.chart().logical_w,SC.chart().x_scale);
        }
        const auto logical=axis?SC.chart().logical_h:SC.chart().logical_w;
        const auto physical=axis?SC.chart().height:SC.chart().width;
        lo=std::max(double(sc[axis]),std::floor(lo*physical/logical)-1);
        hi=std::min(double(sc[axis])+sc[axis+2],std::ceil(hi*physical/logical)+1);
        if(hi<=lo) return false;
        dst[axis]=static_cast<std::uint32_t>(lo);dst[axis+2]=static_cast<std::uint32_t>(hi-lo);
    }
    return true;
}

bool scene_material_af(const std::uint32_t *s, const ScenePrimitive &r,
                       std::span<const std::uint32_t> replacement) {
    // This bit belongs to a shape's vertices, not to its shared setup. UI,
    // feedback and alpha-gated effects keep their authored sampler.
    if ((r.kind()!=ScenePrimitive::Kind::triangle || (r.provenance&0x700u)) || (s[0]&(2u|8u|64u|512u|16384u))!=(2u|512u|16384u) ||
        !((s[7]>>8)&2u)) return false;
    if (!replacement.empty()) return !(replacement[6]&256u); // bounded immutable, not painted2d
    if (!(r.provenance&hw::kSceneStaticTexture) || !(s[14]<=2 || s[14]==0x0au)) return false;

    return true;
}

void stock_triangle_address(std::array<std::uint32_t,kHwSetup> &words) {
    unsigned eligible=1,regions=0,bits=0;
    for (unsigned axis=0;axis<2;++axis) {
        const auto mode=(words[7]>>(24+2*axis))&3u;
        const auto size=1u<<((words[15]>>(8*axis))&15u); // GS TEX0.TW / TH
        const auto limits=words[18+axis],lo=limits&65535u,hi=limits>>16;
        const auto mask=mode==0 ? size-1 : mode==3 ? lo : 0xffffffffu;
        const auto bounds=mode==1 ? (size-1)<<16 : mode==2 ? limits : 0xffff0000u;
        words[42+axis]=mask;
        words[44+axis]=bounds;
        if (mode==3) bits|=hi<<(16*axis);
        if (mode==2) regions|=2u<<axis;
        if (mode==3 || (mode==2 && (lo>hi || hi>=size))) eligible=0;
    }
    words[46]=bits;
    words[47]=eligible|regions;
}

bool scene_feedback_target_edges(std::size_t begin, const ScenePrimitive &r, bool full_surface) {
    const auto edge = [](float at, unsigned pixels, unsigned logical) {
        return float(double(scene_projected_edge(at,pixels,logical))*logical/pixels);
    };
    const auto x_edge = [&](float at) {
        const float cell=std::ceil(at);
        return edge(!full_surface ? scene_project_x(cell) : cell,SC.chart().width,SC.chart().logical_w);
    };
    const auto y_edge = [&](float at) {
        return edge(std::ceil(at),SC.chart().height,SC.chart().logical_h);
    };
    const float x0=x_edge(r.rectangle().origin[0]), x1=x_edge(r.rectangle().origin[0]+r.rectangle().extent[0]);
    const float y0=y_edge(r.rectangle().origin[1]), y1=y_edge(r.rectangle().origin[1]+r.rectangle().extent[1]);
    if ((x0==x1 || y0==y1) && !r.effect) return false;
    const float xy[6][2]={{x0,y0},{x1,y0},{x0,y1},{x1,y0},{x1,y1},{x0,y1}};
    for (unsigned i=0; i<6; ++i) {
        auto &v=LV.vertices[begin+i];v.x=xy[i][0];v.y=xy[i][1];
    }
    return true;
}

void scene_discrete_target_edges(std::size_t begin, unsigned width, unsigned height,
                                 unsigned logical_w, unsigned logical_h) {
    const auto edge=[](float at,unsigned pixels,unsigned logical) {
        const auto clipped=static_cast<unsigned>(std::clamp(at,0.0f,float(logical)));
        return float(double(scene_edge(clipped,pixels,logical))*logical/pixels);
    };
    for (auto i=begin;i<LV.vertices.size();++i) {
        auto &v=LV.vertices[i];v.x=edge(v.x,width,logical_w);v.y=edge(v.y,height,logical_h);
    }
}
} // namespace live

void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const SceneSurfaceBinding &requested) {
    using namespace live;
    // At most the first refusal at each stage per audited ingress frame.
    // A projected draw can be processed before the display source is sealed.
    // Neither the ingress frame nor this queue cursor identifies a present.
    static std::array<std::uint64_t,3> last{};
    const auto i = static_cast<std::size_t>(stage);
    if (last[i] == ingress_frame) return;
    last[i] = ingress_frame;
    constexpr const char *stages[] = {"visibility", "owner", "scene"};
    const auto working=portrait_target();
    const auto u64=[](auto value){return static_cast<unsigned long long>(value);};
    std::fprintf(stderr,"[at1-wide-refusal] ingress=%llu command=%u stage=%s reason=%s requested=%llu/%llu,%ux%u,%02x/%02x working=%llu/%llu,%ux%u,%02x/%02x valid=%u wide=%u depth=%u gen=%llu boundary=%llu\n",
        u64(ingress_frame),command,stages[i],reason,
        u64(requested.color),u64(requested.depth),requested.width,requested.height,requested.color_format,requested.depth_format,
        u64(working.color),u64(working.depth),working.width,working.height,working.color_format,working.depth_format,
        unsigned(SC.target().valid),unsigned(SC.chart().widescreen),unsigned(SC.target().depth),u64(SC.target().gen ? SC.target().gen->id : 0),u64(SC.source_frame));
}

bool scene_unclipped_visible(const std::uint32_t *s, const ScenePrimitive &r, int portrait_dx,
                             const char **refusal) {
    using namespace live;
    const auto reject = [&](const char *reason) {
        if (refusal) *refusal = reason;
        return false;
    };
    // Ingress sees source geometry, not an attachment lease. The current
    // working target may be a narrow offscreen pass while this draw belongs
    // to the wide display chart. Resolve attachment ownership in scene_batch.
    const auto &output = scene_output;
    if (!SC.on || !output.widescreen || output.x_scale >= ::at1::camera::classic_x_scale ||
        !output.width || !output.height ||
        !output.logical_w || !output.logical_h) return reject("no wide extent");
    if (s[2] != output.logical_w || s[3] > 1) return reject("target layout");
    if (!scene_full_x_scissor(s[10],output.logical_w)) return reject("non-full horizontal scissor");
    const auto kind = unsigned(r.kind());
    float left, right, top, bottom;
    if (kind == 0) {
        left = std::min({r.triangle().points[0][0],r.triangle().points[1][0],r.triangle().points[2][0]}); right = std::max({r.triangle().points[0][0],r.triangle().points[1][0],r.triangle().points[2][0]});
        top = std::min({r.triangle().points[0][1],r.triangle().points[1][1],r.triangle().points[2][1]}); bottom = std::max({r.triangle().points[0][1],r.triangle().points[1][1],r.triangle().points[2][1]});
    } else if (kind == 1) {
        left = std::min(r.rectangle().origin[0],r.rectangle().origin[0]+r.rectangle().extent[0]); right = std::max(r.rectangle().origin[0],r.rectangle().origin[0]+r.rectangle().extent[0]);
        top = std::min(r.rectangle().origin[1],r.rectangle().origin[1]+r.rectangle().extent[1]); bottom = std::max(r.rectangle().origin[1],r.rectangle().origin[1]+r.rectangle().extent[1]);
    } else return reject("unsupported primitive"); // discrete cells need no world-frustum extension
    const float clip_top = float(s[11] & 65535u), clip_bottom = float((s[11] >> 16) + 1u);
    if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(top) || !std::isfinite(bottom) ||
        !(left < right && top < bottom)) return reject("invalid projected bounds");
    const auto project = [&](float x) {
        return scene_project_x(x,output.logical_w,output.x_scale)+portrait_dx;
    };
    if (!(project(right) > 0 && project(left) < output.logical_w &&
          bottom > std::max(0.0f,clip_top) && top < std::min(float(output.logical_h),clip_bottom)))
        return reject("outside native aperture");
    return true;
}

SceneWrites scene_attachment_writes(const std::uint32_t *s) noexcept {
    const auto flags=s[0], modes=s[7];
    const bool depth_test=(flags&512u) && ((modes>>8)&3u)>1u;
    if (s[3] > 1) {
        const bool depth_write=(flags&(512u|32u))==512u;
        return {true,depth_write,depth_write||depth_test}; // unproved color format
    }
    if ((flags & 128u) && s[3] == 1) return {}; // CT24 DATE
    if ((flags & 512u) && !(modes & (3u << 8))) return {}; // ZTST NEVER
    bool color=true;
    bool depth=(flags & (512u | 32u)) == 512u;
    std::uint32_t mask=s[3] ? 0xffffffu : ~0u;
    if ((flags & 64u) && !(modes & 7u)) { // ATST NEVER
        switch ((modes >> 4) & 3u) {
        case 0: return {}; // KEEP
        case 1: depth=false; break; // FB_ONLY
        case 2: color=false; break; // ZB_ONLY
        case 3: depth=false; mask=0xffffffu; break; // RGB_ONLY, alpha preserved
        }
    }
    const bool color_write=color&&(s[4]&mask)!=mask;
    return {color_write,depth,depth || (color_write && depth_test)};
}

bool scene_no_attachment_write(const std::uint32_t *s) noexcept {
    return !scene_attachment_writes(s).any();
}

SceneWrites scene_batch_writes(const SceneBatch &b) noexcept {
    SceneWrites result;
    if (b.primitives.empty() || b.materials.empty()) return {true,true,true,false};
    std::uint32_t last=~0u;
    for (std::uint32_t i=0;i<b.primitives.size();++i) {
        const auto &r=b.primitives[i];
        // Never allow an invalid setup index through to material intake,
        // even after both attachment writes have already been established.
        if (r.material>=b.materials.size()) return {true,true,true,false};
        if ((result.color && result.depth) || r.material==last) continue;
        last=r.material;
        const auto access=scene_attachment_writes(b.materials[r.material].raster.data());
        result.color|=access.color;
        result.depth|=access.depth;
        result.needs_depth|=access.needs_depth;
    }
    return result;
}

bool scene_full_opaque_rect(const live::Gen &g, const ScenePrimitive &r,
                                   const std::uint32_t *s, unsigned color_format) {
    using namespace live;
    constexpr unsigned allowed=32u|512u|2048u; // depth mask/test, color clamp
    const auto test=s[7];
    if (r.effect || (r.kind()!=ScenePrimitive::Kind::rectangle || r.provenance) || (s[0]&~allowed) || (test&(3u<<28)) ||
        ((s[0]&512u) && ((test>>8)&3u)!=1u) ||
        s[2]!=SC.chart().logical_w || s[3]!=color_format || SC.target().gen->surface_layout.color_format!=color_format || s[4] ||
        !SC.chart().width || !SC.chart().height || !SC.chart().logical_w || !SC.chart().logical_h || !scene_full_x_scissor(s[10]) ||
        (s[11]&65535u) || (s[11]>>16)<SC.chart().logical_h-1) return false;
    // Same f32 endpoints as scene_shape_vertices. This exact full-surface
    // case bypasses Hor+ X projection; viewport clipping leaves one covered
    // sample centre per pixel, including the wide aperture and diagonal.
    const auto spans=[](float from, float distance, float logical) {
        const float end=from+distance;
        return from>=-logical && from<=0.f && end>=logical && end<=2.f*logical;
    };
    if (!spans(r.rectangle().origin[0],r.rectangle().extent[0],float(SC.chart().logical_w)) || !spans(r.rectangle().origin[1],r.rectangle().extent[1],float(SC.chart().logical_h))) return false;
    // Gen owns only the one-layer, one-mip, single-sample 2D attachments
    // created by make_gen/make_depth. Recycling matches physical/logical
    // dimensions and scale; shared Z is moved from a matching generation.
    return g.scale==1 && g.w==int(SC.chart().width) && g.h==int(SC.chart().height) &&
        g.logical_w==SC.chart().logical_w && g.logical_h==SC.chart().logical_h && g.color;
}

bool scene_full_ct32_backdrop(const live::Gen &g,const ScenePrimitive &r,const std::uint32_t *s) {
    using namespace live;
    // Z32 ALWAYS can also omit the destination snapshot and seed exact Z.
    return s[0]==(512u|2048u) && s[6]==0x30u && SC.target().gen->surface_layout.depth_format==0x30u && SC.target().depth &&
        g.depth_owner && g.depth && g.depth==g.depth_owner->texture &&
        g.depth_owner->integer &&
        scene_full_opaque_rect(g,r,s,0u);
}

bool scene_color_fork_compatible(const live::Gen *g,std::uint32_t logical_w,
                                       std::uint32_t logical_h,bool wide,float x_scale,
                                       std::uint32_t width,std::uint32_t height,std::uint64_t resource) {
    return g && resource && g->color_resource==resource &&
        g->logical_w==logical_w && g->logical_h==logical_h &&
        g->widescreen==wide && g->x_scale==x_scale &&
        g->w==int(width) && g->h==int(height);
}

void scene_batch(const SceneBatch &b, bool mipmapped) {
    using namespace live;
    PortraitIntake portraits{b.portraits,0,b.portrait_ordinals_valid};
    PartyIntake party{b.party,b.party_ordinals_valid};
    if(!b.primitives.size()) return;
    if(!SC.on || b.primitives.empty() || b.materials.empty() || !b.width || !b.height ||
       (b.color_format!=0 && b.color_format!=1 && b.color_format!=2 && b.color_format!=0x0au &&
        b.color_format!=0x30u && b.color_format!=0x31u && b.color_format!=0x32u && b.color_format!=0x3au))
        throw std::runtime_error("Native draw has an invalid target or unavailable renderer");
    const auto source_access=scene_batch_writes(b);
    if(!source_access.valid) throw std::runtime_error("Native draw has an invalid primitive setup");
    const bool ordinary=b.portraits.empty() && b.party.empty();
    const bool capture_snapshot_gate=snapshot_census_enabled();
    const auto effects=ordinary ? source_access : SceneWrites{true,b.zwrite,source_access.needs_depth};
    if(!effects.any()) return;
    const auto refuse=[&](const char *reason) {
        if(b.wide_only && b.audit_wide) scene_audit_wide_refusal(WideRefusal::scene,reason,b.frame,LV.at,
            {b.color_resource,b.depth_resource,b.color_format,b.depth_format,b.width,b.height});
        scene_refuse(reason);
        throw std::runtime_error(std::string("Native draw could not be recorded: ")+reason);
    };
    scene_bind_target(b);
    const bool backdrop=ordinary && !b.wide_only &&
        !mipmapped && std::ranges::none_of(b.materials, [](const auto &material) { return bool(material.replacement); }) &&
        scene_full_ct32_backdrop(*SC.target().gen,b.primitives.front(),b.materials[b.primitives.front().material].raster.data());

    // Stage an ordinary preserving fork first: intake can still roll back
    // the entire batch, including the solid draw, on any subsequent refusal.
    const auto fork_at=LV.ops.size();
    const bool auxiliary_fork=b.wide_only || !b.pointer_parts.empty();
    const bool color_fork=effects.color || auxiliary_fork;
    const auto fork_reason=effects.color ? SceneForkReason::raster_color :
        auxiliary_fork ? SceneForkReason::raster_auxiliary : SceneForkReason::raster_motion_depth;
    if(color_fork && !writable_scene(SC.target().gen.get(),fork_reason,b.trace_display_bank ? b.input_source : 0)) {
        refuse("sealed color allocation");return;
    }
    if (effects.color) pointer_color_write(*SC.target().gen,b.input_source);
    const bool detach_backdrop=backdrop && LV.ops.size()!=fork_at;
    SC.target().gen->surface_layout.color=effects.color;
    SC.target().gen->surface_layout.depth=effects.depth;
    const auto full_clear=[&](const ScenePrimitive &r,const std::uint32_t *s,const Look &l) {
        const auto color_mask=b.color_format==1 ? 7u : 15u;
        return !r.effect && !l.native_compose && unsigned(r.kind())==1 && !(s[0]&(2u|4u|8u|64u)) && l.ztest==0 &&
            !(s[7]&(2u<<28)) && l.mask==color_mask && !(s[10]&65535u) && !(s[11]&65535u) &&
            (s[10]>>16)>=SC.chart().logical_w-1 && (s[11]>>16)>=SC.chart().logical_h-1 &&
            r.rectangle().origin[0]<=0 && r.rectangle().origin[1]<=0 && r.rectangle().origin[0]+r.rectangle().extent[0]>=SC.chart().logical_w && r.rectangle().origin[1]+r.rectangle().extent[1]>=SC.chart().logical_h;
    };
    bool opened=false,pending_depth=false,wrote_depth=false;
    const std::uint32_t first=0;
    const auto v0 = LV.vertices.size(), s0 = LV.setups.size(), r0 = LV.runs.size(), o0 = LV.ops.size();
    const auto fail = [&](const char *why) {
        LV.vertices.resize(v0); LV.setups.resize(s0); LV.material_sources.resize(s0/kHwSetup);
        LV.runs.resize(r0); LV.ops.resize(o0);
        refuse(why);
    };
    std::size_t pending = r0, extendible_bank_end=0;
    bool pending_backdrop = false, pending_color_overwrite=false, pending_rgb_overwrite=false;
    std::size_t backdrop_at=~std::size_t(0);
    const auto emit = [&](bool snapshot, Gen *bank = nullptr,
                          const ::at1::display_resources::RasterBand &capture={}) {
        if (pending == LV.runs.size()) return;
        LOp &o = push_op(LOp::Draw, SC.target().gen.get());
        o.destination_snapshot=std::any_of(LV.runs.begin()+pending,LV.runs.end(),
            [](const Run &run) {
                const auto si=LV.vertices[run.first_vertex].si&0x3fffffffu;
                return run.look.native_compose &&
                    (scene_copy_exact_depth(run.look) || !LV.setups[std::size_t(si)*kHwSetup+51]);
            });
        o.clear = opened;
        o.surface_layout.depth=pending_depth || opened;
        wrote_depth|=o.surface_layout.depth;
        pending_depth=false;
        o.backdrop = pending_backdrop;
        o.full_color_overwrite=pending_color_overwrite;
        o.full_rgb_overwrite=pending_rgb_overwrite;
        // Only the one actual constant-color draw with proven full RGBA
        // coverage and Z=0 can stand for a native attachment clear. Never
        // reinterpret positions, materials or arbitrary GIF/GS primitives.
        // The backdrop specialization may use the native composition shader
        // without a destination read (`w[51]`), so its pipeline tag is not a
        // reason to reject this independently certified overwrite.
        if (o.motion_epoch && pending_backdrop && !snapshot && !bank &&
            LV.runs.size()==pending+1 && LV.runs[pending].shapes==1 && !b.primitives.front().depth) {
            const auto color=b.primitives.front().rgba[1];
            o.motion_clear={{std::uint8_t(color),std::uint8_t(color>>8),std::uint8_t(color>>16),std::uint8_t(color>>24)}};
            o.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
        }
        if (pending_backdrop) backdrop_at=LV.ops.size()-1;
        o.src = snapshot ? SC.target().gen.get() : bank;
        o.src_frozen = snapshot;
        o.sampled_color = capture;

        o.run_first = static_cast<std::uint32_t>(pending);
        o.run_count = static_cast<std::uint32_t>(LV.runs.size() - pending);
        pending = LV.runs.size(); opened = false;
        pending_backdrop = pending_color_overwrite = pending_rgb_overwrite = false;
    };
    std::uint32_t rgba8_draws = 0;
    bool color_initialized = !opened;
    std::bitset<at1::presented_geometry::parts_capacity> pointer_recorded;
    const std::uint32_t *last_classified_setup = nullptr;
    Look classified;
    for (std::uint32_t i = first; i < b.primitives.size(); ++i) {
        const auto *portrait = portraits.at(i);
        const auto *part = party.at(i);
        const auto &r=b.primitives[i];
        const auto &material = b.materials[r.material];
        const auto *s = material.raster.data();
        const auto &owned_image = material.image;
        const auto surface_source = !owned_image ? material.surface : 0;
        const auto &band=material.raster_band;
        // The logical band is decoded to its own attachment before this
        // draw. A physical-grid draw samples the capture texture directly.
        if(band && (!band.valid() || !*band.raster ||
           (band.grid==::at1::display_resources::RasterGrid::physical && band.raster->color==SC.target().gen->color) ||
           band.raster->logical_w!=::at1::backdrop::width || band.raster->logical_h!=::at1::backdrop::height ||
           owned_image || surface_source || material.replacement ||
           s[SceneRasterState::texture_psm]!=1 || (s[0]&(2u|16u))!=(2u|16u) || unsigned(r.kind())!=1))
            return fail("invalid captured backdrop band");
        const bool backdrop_draw = i==0 && backdrop;
        // A draw with no physical samples cannot read or write the native
        // attachments. Refuse only a material that could affect the picture.
        std::uint32_t sc[4];
        scene_physical_scissor(s,sc);
        if (!sc[2] || !sc[3]) continue;
        SC.culprit[0] = unsigned(r.kind())|r.provenance; SC.culprit[1] = s[0]; SC.culprit[2] = s[7];
        SC.culprit[3] = s[15]; SC.culprit[4] = s[14]; SC.culprit[5] = b.primitives.size();
        // A proven non-writer needs no texture, depth attachment, pipeline or
        // replacement even when its effective material is supported.
        if (ordinary && scene_no_attachment_write(s)) continue;
        std::array<std::uint32_t,kSetupWords> resolved;
        const bool resolved_alpha=!r.effect && resolve_screen_alpha(r,material.raster,resolved);
        if (resolved_alpha) s=resolved.data();
        if (resolved_alpha || s != last_classified_setup) {
            const auto &replacement=material.replacement;
            if(replacement && ((s[0]&2u)==0 || !scene_replacement_payload(replacement)))
                return fail("replacement image bounds or format");
            classified = classify(s, decodable_of(s));
            last_classified_setup = resolved_alpha ? nullptr : s;
        }
        // Reuse the source setup result and keep per-shape changes local.
        Look l = classified;
        if (!l.ok) return fail(l.why);
        if (l.skip) continue;
        const auto &replacement=material.replacement;
        const auto rgba8=replacement ? std::span<const std::uint32_t>(replacement.descriptor) :
            std::span<const std::uint32_t>{};
        l.scene_rgba8=bool(replacement);
        if (!scene_discrete_shape_ok(s,r)) return fail("invalid discrete primitive");
        const bool triangle = unsigned(r.kind()) == 0;
        const auto primitive_kind=unsigned(r.kind());
        l.sloped_depth=(s[0]&512u) && (r.effect || s[6]==0x30u || r.depth>s[23] ||
            (triangle && (r.depth_delta[0]!=0 || r.depth_delta[1]!=0)) || (primitive_kind==2 && r.depth_delta[0]!=0));
        if ((l.ztest || l.zwrite) && (!SC.target().depth || !SC.target().gen->depth_owner ||
            SC.target().gen->depth_owner->resource!=b.depth_resource)) return fail("unowned depth");
        std::int32_t feedback_offset[2]{};
        std::uint32_t feedback_phase[2]{};
        Gen *native_source=owned_image ? nullptr : scene_native_source(s,!rgba8.empty(),surface_source);
        if(surface_source && rgba8.empty() && !native_source) {
            const auto reason="native surface source unavailable (texture surface="+std::to_string(surface_source)+
                ", sampler format="+std::to_string(s[SceneRasterState::texture_psm])+
                ", target surface="+std::to_string(b.color_resource)+
                ", source frame="+std::to_string(b.input_source)+")";
            return fail(reason.c_str());
        }
        const bool charted_source=native_source!=nullptr;
        const bool feedback = charted_source && native_source==SC.target().gen.get();
        Gen *bank_copy = charted_source && !feedback ? native_source : nullptr;
        bool physical_bank_copy=false;
        // A full CT24 identity copy preserves every physical texel, including
        // the wide side bands. General UV sampling maps into the source chart.
        if (!r.effect && bank_copy && (r.kind()==ScenePrimitive::Kind::rectangle && !(r.provenance&~hw::kSceneRenderedTexture)) && s[14]==PSMCT24) {
            const auto *retained=retained_color(surface_source);
            if (retained && retained->gen.get()==bank_copy && retained->non_movie_source) {
                const auto &g=*bank_copy;
                const scene_bank_copy::Chart chart{SC.chart().logical_w,SC.chart().logical_h,SC.chart().width,SC.chart().height,SC.chart().widescreen,SC.chart().x_scale};
                const scene_bank_copy::Chart source_chart{g.logical_w,g.logical_h,unsigned(g.w),unsigned(g.h),g.widescreen,g.x_scale};
                const scene_bank_copy::Source source{retained->gen->surface_layout.color_format,source_chart,true,
                    g.color_resource!=SC.target().gen->color_resource,g.color_resource};
                physical_bank_copy=scene_bank_copy::plan(r,s,chart,source,color_initialized,mipmapped,false,
                    hw::kSceneRenderedTexture,l.native_compose || (s[0]&8u),SC.target().gen->color_resource).admit;
            }
        }
        std::array<std::uint32_t,2> surface_cells{};
        const bool surface_cell_centers=!r.effect && surface_source && charted_source && !physical_bank_copy &&
            !mipmapped && !(s[0]&16384u) && native_sprite_sampling::unit_texel_centers(s,r,surface_cells);
        std::array<std::uint32_t,2> sprite_bounds{};
        const unsigned static_sprite_scale = feedback ? 0u :
            scene_static_sprite_scale(s,r,l.scene_rgba8,sprite_bounds);
        // Self-feedback observes the preceding ordered write to the source.
        // Integer Z and integer color are independent dependencies. A
        // material which writes source color and has only whole-byte masks
        // can keep masked lanes in the actual native color attachment.
        // No destination image is needed merely because Z is exact.
        // Placement belongs to the individual record, even when its batch also carries HUD members.
        const bool fixed_placement=!portrait && !part && !b.wide_only && !feedback && !bank_copy;
        const bool plain_material=fixed_placement && !l.scene_rgba8;
        // A named surface supplies the source texel separately, including
        // the frozen source of a self-read. The color equation and write mask
        // decide independently whether the old destination color is needed.
        const bool ordinary_color=plain_material ||
            (ordinary && !b.wide_only && charted_source && !l.scene_rgba8);
        const bool flat_source_z=!r.effect && ((triangle && r.depth_delta[0]==0.f && r.depth_delta[1]==0.f) || primitive_kind==1);
        const bool compare_candidate=plain_material && l.native_compose && l.ztest && flat_source_z;
        const bool flat_z32=compare_candidate && s[6]==PSMZ32 && s[23]==~0u && r.depth<0xffffffu;
        // A depth writer must already output sample_depth explicitly. A
        // read-only compare may use it without altering any stored Z.
        const bool narrow_format=((s[6]==PSMZ16 || s[6]==PSMZ16S) && s[23]==0xffffu) ||
            (s[6]==PSMZ24 && s[23]==0xffffffu);
        const bool flat_narrow=compare_candidate && narrow_format && (l.sloped_depth || !l.zwrite);
        // No color output can affect Z; DATE is the only destination
        // color test that remains when every channel is masked.
        bool depth_snapshot_only=ordinary_color && l.native_compose && !l.mask && !(s[0]&128u);
        const auto modes=s[7];
        const auto a=(modes>>12)&3u,b_op=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        // Every vertex of an untextured rectangle uses the second endpoint's
        // alpha. The ordinary source-over equation reduces to Cs at 0x80.
        const bool unit_source_over=!r.effect && primitive_kind==1 && !(s[0]&2u) && (r.rgba[1]>>24)==128u &&
            ((modes>>12)&0x3ffu)==0x44u;
        const bool source_rgb=!(s[0]&8u) || unit_source_over ||
            (a<3u && b_op<3u && c<3u && d==0u && (a==b_op || (c==2u && (s[9]&255u)==0u)));
        if (g_native_color_state && ordinary_color && l.native_compose && !(s[0]&128u) && source_rgb) {
            // FB_ONLY writes RGBA on either outcome. KEEP and ZB_ONLY discard
            // failed color. Only conditional RGB_ONLY needs the previous alpha.
            const auto test=(s[0]&64u) ? modes&7u : 1u;
            const bool rgb_only=test!=1 && ((modes>>4)&3u)==3;
            const bool ct32=s[3]==0u && !(s[0]&65536u) &&
                (!rgb_only || test==0 || (s[4]>>24)==255u);
            if (ct32 && rgb_only && test==0) l.mask&=7u;
            const bool ct24=s[3]==1u;
            if (ct32 || ct24) {
                unsigned channels=0;
                bool whole_bytes=true;
                for (unsigned i=0;i<(ct32 ? 4u : 3u);++i) {
                    const auto lane=(s[4]>>(i*8))&255u;
                    whole_bytes &= lane==0u || lane==255u;
                    if (!lane) channels|=1u<<i;
                }
                if (whole_bytes) { l.mask &= channels; depth_snapshot_only=true; }
            } else if (s[3]==2u || s[3]==10u) {
                // Both packed color formats retain only these mask bits.
                // RGB_ONLY may preserve the packed alpha bit, and DIMX
                // currently uses the snapshot extent as its physical chart.
                const bool keep_alpha=(s[0]&64u) && (modes&7u)!=1u && (modes&0x30u)==0x30u;
                if (!(s[4]&0x80f8f8f8u) && !keep_alpha && !(s[0]&65536u))
                    depth_snapshot_only=true;
            }
        }
        const unsigned attachment_color=ordinary_color && (triangle || primitive_kind==1)
            ? native_attachment_blend(s,l) : 0;
        // Flat byte fills carry their finished color and exact depth on the
        // primitive. Channel masks, write enables and eligible depth tests
        // remain native attachment state. A comparison requiring old R32
        // still runs the general fragment shader.
        l.solid_screen=g_native_color_state && plain_material && depth_snapshot_only && s[3]<=1 &&
            !(s[0]&(2u|4u|8u|128u|1024u)) && ((modes>>28)&3u)<2 &&
            (!(s[0]&64u) || (modes&7u)<=1) && !l.two_pass && l.sloped_depth && flat_source_z &&
            (primitive_kind==1 || (triangle && r.rgba[0]==r.rgba[1] && r.rgba[0]==r.rgba[2]));
        depth_snapshot_only |= attachment_color!=0;
        // Integer color composition is not itself a read dependency. The
        // attachment mask above can eliminate old RGBA while ZTST=ALWAYS needs
        // no exact-depth snapshot. Do not split their render pass with an
        // empty Copy operation; their ordered writes stay in the attachment.
        const bool copy_destination = l.native_compose && !backdrop_draw &&
            (!depth_snapshot_only || scene_copy_exact_depth(l));
        const bool snapshot = feedback || copy_destination;
        if (bank_copy) emit(false); // unlike self feedback, no copy needed

        if (!sc[2] || !sc[3]) continue;
        const bool full_surface = !r.effect && unsigned(r.kind())==1 && scene_full_x_scissor(s[10]) &&
            !(s[11]&65535u) && (s[11]>>16)>=SC.chart().logical_h-1 &&
            r.rectangle().origin[0]<=0 && r.rectangle().origin[1]<=0 && r.rectangle().origin[0]+r.rectangle().extent[0]>=SC.chart().logical_w && r.rectangle().origin[1]+r.rectangle().extent[1]>=SC.chart().logical_h &&
            (feedback || bank_copy || !(s[0]&(2u|4u)));
        const bool authored_viewport = (r.provenance & kSceneViewportSpace) &&
            SC.chart().logical_w==640 && SC.chart().logical_h==448 && scene_full_x_scissor(s[10]);
        const bool viewport_space=full_surface || authored_viewport;
        const bool overwrite = full_clear(r, s, l);
        if (overwrite) { scene_portrait_discard(PortraitDiscard::Current); scene_party.discard_unfinished_picture(); }
        // The authenticated portrait/stone packets set PRIM.ABE. Their
        // color-only CT24 source-over also owns an ordered destination copy.
        const bool portrait_source_over=(s[0]&(2u|8u|16u|128u|1024u))==(2u|8u|16u) &&
            s[3]==1u && !(s[4]&0xffffffu) && ((s[7]>>12)&0xffu)==0x44u && !l.zwrite;
        const bool portrait_material=portrait_source_over || (!l.native_compose && !(s[0]&8u));
        const auto dx = !r.effect && portrait && portrait_material && SC.chart().widescreen && SC.chart().x_scale<::at1::camera::classic_x_scale &&
            SC.chart().logical_w==640 && !feedback && !bank_copy && !full_surface &&
            scene_full_x_scissor(s[10]) && unsigned(r.kind())==1 && r.rectangle().extent[0]>0 && r.rectangle().extent[1]>0 &&
            std::isfinite(r.rectangle().origin[0]+r.rectangle().extent[0]) && std::isfinite(r.rectangle().origin[1]+r.rectangle().extent[1])
            ? portrait_shift(portrait->source.family,SC.target().gen->logical_w,SC.target().gen->x_scale) : 0.f;
        PortraitPiece shifted;

        std::size_t first_snapshot{};
        if (snapshot) {
            std::uint32_t destination[4]{};
            if(r.effect)std::copy_n(sc,4,destination);
            else if (!l.native_compose && !scene_primitive_destination(r,viewport_space,sc,destination)) {
                if (!dx) continue;
                std::fill_n(destination,4,0u);
            }
            if (dx && !l.native_compose) {
                std::uint32_t moved[4];
                if (scene_sprite_destination(r,false,sc,moved,dx))
                    std::copy_n(moved,4,shifted.copy_rect.begin());
            }
            emit(false); // all earlier draws must execute before the snapshot
            first_snapshot=LV.ops.size();
            if (feedback) {
                auto &source_copy=push_op(LOp::SourceCopy,SC.target().gen.get());
                source_copy.rect[0]=source_copy.rect[1]=0;
                source_copy.rect[2]=SC.chart().width;source_copy.rect[3]=SC.chart().height;
            }
            if (copy_destination && !l.native_compose) {
                shifted.copy = LV.ops.size();
                LOp &copy = push_op(LOp::Copy, SC.target().gen.get());
                copy.copy_exact_depth = scene_copy_exact_depth(l);
                std::memcpy(copy.rect,destination,sizeof destination);
            }
            // Pure feedback binds the frozen source and reads live hardware Z;
            // it does not need either of the separate destination planes.
        }
        const bool indexed_sprite = !r.effect && scene_indexed_point_sprite(s, r, false);
        const bool atlas_bounds = indexed_sprite && !l.scene_rgba8;
        // A full-page replacement preserves each guest texel's identity (but
        // has more samples per texel). Cropped/transformed replacements do not
        // share that contract and use the declared source sampling policy.
        const auto tw = s[15]&255u, th = s[15]>>8;
        const bool replacement_bounds = indexed_sprite && !rgba8.empty() &&
            !rgba8[2] && !rgba8[3] && tw <= 11 && th <= 11 &&
            rgba8[4] == (1u<<tw) && rgba8[5] == (1u<<th);
        std::array<std::int32_t,2> cell_offset{};
        unsigned cell_mirror_axes=0;
        const bool point_cells=!r.effect && !l.scene_rgba8 && !full_surface &&
            native_sprite_sampling::point_cells(s,r,sprite_bounds,cell_offset,cell_mirror_axes);
        // Integer depth origins and sampling charts are primitive-local.
        auto si=static_cast<std::uint32_t>(LV.setups.size()/kHwSetup);
        LV.setups.resize(LV.setups.size()+kHwSetup,0);
        LV.material_sources.emplace_back();
        if(replacement)LV.material_sources.back()=replacement.image;
        else if(owned_image)LV.material_sources.back()=owned_image;
        auto *w = LV.setups.data() + std::size_t(si) * kHwSetup;
        std::memcpy(w, s, kSetupWords * 4);
        w[40] = 0;
        w[48]=r.depth;
        w[49]=l.sloped_depth;
        w[50]=authored_viewport ? 0u : scene_x_projection(SC.chart().x_scale);
        w[51]=attachment_color ? attachment_color : unsigned(backdrop_draw || depth_snapshot_only);
        w[52] = material.mip_policy;
        if(replacement)std::ranges::copy(replacement.descriptor,w+kHwReplacement);
        if (band && band.grid==::at1::display_resources::RasterGrid::physical) {
            w[41]=4194304u;
            w[44]=band.top;
            w[45]=band.padding;
            w[46]=scene_x_projection(band.raster->x_scale);
            w[47]=band.raster->scale;
        } else if (charted_source && !physical_bank_copy) {
            w[41]=4096u;
            if(surface_source && scene_surface_only_source(s,r,*native_source,mipmapped,
                surface_cell_centers ? &surface_cells : nullptr, feedback ? LV.ops[first_snapshot].rect : nullptr))w[41]|=kSurfaceOnlySource;
            w[44]=native_source->logical_w;
            w[45]=native_source->logical_h;
            w[46]=scene_x_projection(native_source->x_scale);
            w[47]=native_source->surface_layout.color_format;
        } else if (feedback || bank_copy) {
            w[41] = 8u; // exact physical sample from an ordered native color view
            w[44] = static_cast<std::uint32_t>(feedback_offset[0]);
            w[45] = static_cast<std::uint32_t>(feedback_offset[1]);
            w[46] = feedback_phase[0]; // exact bilinear X phase / 256
            w[47] = feedback_phase[1]; // exact bilinear Y phase / 256
        } else if (material.sample_u) {
            using namespace native_sprite_sampling;
            const auto upper_center=(material.sample_u>>16)-1u;
            const auto centers=(material.sample_u&65535u)|(upper_center<<16);
            // The producer only supplies this chart for V at or above its
            // first possible texel center. Keep the existing V sampling.
            Footprint{{centers,0xffff0000u},Chart::linear_centers}.apply(w);
        } else if (point_cells || atlas_bounds) {
            using namespace native_sprite_sampling;
            Footprint footprint;
            if(point_cells) {
                footprint={sprite_bounds,Chart::source_cells,cell_offset,cell_mirror_axes};
            } else {
                footprint.bounds={point_span(r.rectangle().origin[0],r.rectangle().extent[0],r.stq[0][0],r.stq[1][0]),
                                  point_span(r.rectangle().origin[1],r.rectangle().extent[1],r.stq[0][1],r.stq[1][1])};
            }
            footprint.apply(w,SC.chart().width);
        } else if (static_sprite_scale && (static_sprite_scale==1 || !mipmapped)) {
            using namespace native_sprite_sampling;
            Footprint footprint{sprite_bounds,Chart::linear_centers};
            if (!(s[0]&16384u) && !mipmapped) {
                footprint.chart=Chart::source_cells;footprint.scale=static_sprite_scale;
                for(unsigned axis=0;axis<2;++axis) {
                    const auto start=r.rectangle().origin[axis],end=start+r.rectangle().extent[axis];
                    const bool reverse=(r.stq[1][axis]<r.stq[0][axis])!=(end<start);
                    if(reverse)footprint.mirror_axes|=1u<<axis;
                    const auto origin=static_cast<std::int32_t>(std::min(start,end));
                    const auto bound=static_cast<std::int32_t>((reverse ? sprite_bounds[axis]>>16 : sprite_bounds[axis]&65535u)*static_sprite_scale);
                    footprint.offset[axis]=reverse ? bound+origin : bound-origin;
                }
            }
            footprint.apply(w,SC.chart().width);
        } else if (replacement_bounds) {
            using namespace native_sprite_sampling;
            const Footprint footprint{{point_span(r.rectangle().origin[0],r.rectangle().extent[0],r.stq[0][0],r.stq[1][0]),
                                       point_span(r.rectangle().origin[1],r.rectangle().extent[1],r.stq[0][1],r.stq[1][1])},Chart::replacement_samples};
            footprint.apply(w);
        }
        // An unmodulated RGB copy between CT24 surfaces observes neither
        // alpha nor depth. The source chart has already excluded wrapping,
        // alternate mip levels and texture replacement.
        constexpr unsigned surface_sprite_flags=1u|2u|16u|32u|512u|2048u|8192u|16384u|32768u;
        l.surface_rgb=!r.effect && g_native_color_state && charted_source && primitive_kind==1 && s[3]==PSMCT24 && s[14]==PSMCT24 &&
            (s[0]&(2u|16u))==(2u|16u) && !(s[0]&~surface_sprite_flags) &&
            !l.zwrite && !l.ztest && !l.native_compose && !l.blend && l.mask==7u &&
            !((modes>>20)&3u) && (modes>>28)<2 && (r.rgba[1]&0xffffffu)==0x808080u &&
            !w[52] && (physical_bank_copy || ((s[0]&16384u) && (w[41]&kSurfaceOnlySource)));
        // CT24 fades and decoded HUD sprites share the same exact color
        // equation and flat Z. Only a textured sprite needs fixed UVs.
        constexpr unsigned blend_flags=8u|512u|2048u|8192u;
        const unsigned texture_flags=(s[0]&2u) ? (2u|16u) : 0u;
        constexpr unsigned sprite_charts=4u|32u|64u|1024u|8192u|16384u;
        const auto sprite_modes=modes&0xf0ffffffu; // wrap modes stay material inputs
        const bool ct24_over_sprite=g_native_color_state && ordinary && primitive_kind==1 && plain_material &&
            l.native_compose && !l.sloped_depth && !l.ztest && l.mask==7 &&
            s[3]==PSMCT24 && !s[4] && !w[40] && !(w[41]&~sprite_charts) && !w[52] &&
            (s[0]&~(32u|16384u|32768u))==(blend_flags|texture_flags) &&
            ((sprite_modes==0x44100u && !w[51]) || (sprite_modes==0x48100u && w[51]==3u));
        l.ct24_sprite=ct24_over_sprite && !l.zwrite;
        // A flat untextured fade still writes Z at zero opacity. Keep its
        // ordered destination read and export both depth representations.
        l.ct24_depth_sprite=ct24_over_sprite && l.zwrite && !texture_flags && !w[51];
        const bool material_af=!feedback && scene_material_af(s,r,rgba8);
        l.captured_band=g_native_color_state && bool(band) && w[41]==4194304u && !w[52];
        l.stock_level_zero=screen_uses_decoded_level_zero(w,l.scene_rgba8,material_af);
        // These charts already select a native framebuffer sample, including
        // the GS addressing for taps outside its physical aperture.
        if (!l.scene_rgba8 && !w[52] && (w[41]==8u || (w[41]&~kSurfaceOnlySource)==4096u)) {
            // Fixed UV point samples cannot use either projective coordinates
            // or neighboring taps in the selected native-surface program.
            l.surface_sampling=(w[0]&(16u|16384u))==16u ?
                SurfaceSampling::fixed_point : SurfaceSampling::level_zero;
        }
        if (!pipelines_ok(l)) return fail("pipeline unavailable");
        // A run can own consecutive triangles that sample the same external
        // capture and use exactly one compiled setup. Extend the published
        // operation in place: a resolve, restore, or other intervening command
        // changes its ordinal and must never be reordered across these reads.
        const bool external_triangles=bank_copy && ordinary && !b.wide_only && triangle &&
            !snapshot && !band && !l.two_pass && !l.native_compose &&
            bank_copy->color && bank_copy->color!=SC.target().gen->color &&
            bank_copy->color_resource!=SC.target().gen->color_resource;
        const bool extend=!r.effect && external_triangles && extendible_bank_end && extendible_bank_end==LV.ops.size() &&
            !LV.runs.back().effect &&
            LV.ops.back().after==LV.at && LV.ops.back().src==bank_copy && LV.runs.back().look==l &&
            std::memcmp(LV.runs.back().scissor,sc,sizeof sc)==0 &&
            std::memcmp(w,w-kHwSetup,kHwSetup*sizeof(*w))==0;
        if (extend) {
            --si;
            w-=kHwSetup;
            LV.setups.resize(LV.setups.size()-kHwSetup);
            LV.material_sources.pop_back();
        } else if (r.effect || LV.runs.size() == pending || LV.runs.back().effect || !(LV.runs.back().look == l) ||
            (LV.vertices[LV.runs.back().first_vertex].si&0x3fffffffu)!=si ||
            std::memcmp(LV.runs.back().scissor, sc, sizeof sc)) {
            Run &run = LV.runs.emplace_back();
            run.first_vertex = static_cast<std::uint32_t>(LV.vertices.size());
            run.look = l;
            std::memcpy(run.scissor, sc, sizeof sc);
        }
        const auto vertex_begin = LV.vertices.size();
        if (unsigned(r.kind()) >= 2) {
            scene_discrete_shape_vertices(r, si, l.sloped_depth);
        }
        else {
            const auto comparison = s[7] & 7u;
            const bool varying_test_alpha = triangle && (s[0] & 64u) && comparison > 1 &&
                (r.effect || (((r.rgba[0] ^ r.rgba[1]) | (r.rgba[0] ^ r.rgba[2])) & 0xff000000u));
            constexpr auto kTruncateTestAlpha = 0x40000000u; // hwdraw.wgsl vertex flag
            constexpr auto kMaterialAf = 0x80000000u;
            scene_shape_vertices(r, si | (varying_test_alpha ? kTruncateTestAlpha : 0u) |
                (material_af ? kMaterialAf : 0u),l.sloped_depth);
        }
        if(surface_cell_centers) {
            // These authored UVs name the original integer sample centers.
            // Move their edge field by half a logical cell before modern
            // center sampling. Keep the native image's physical detail instead
            // of quantizing the source back to one texel per guest cell.
            const float du=.5f*(r.stq[1][0]-r.stq[0][0])/r.rectangle().extent[0];
            const float dv=.5f*(r.stq[1][1]-r.stq[0][1])/r.rectangle().extent[1];
            for(auto at=vertex_begin;at<LV.vertices.size();++at) {
                LV.vertices[at].s-=du;LV.vertices[at].t-=dv;
            }
        }
        const auto discard_primitive=[&] {
            // Only snapshots emitted for this primitive follow first_snapshot.
            // A culled self-read must not materialize the preceding scene.
            if (snapshot) LV.ops.resize(first_snapshot);
            LV.vertices.resize(vertex_begin);
            if (!extend) {
                LV.runs.pop_back();
                LV.setups.resize(std::size_t(si)*kHwSetup);
                LV.material_sources.resize(si);
            }
        };
        if (LV.vertices.size()==vertex_begin && r.effect) {
            // A line/point outside the source scissor may enter at a later
            // sample. Keep its owner and setup with a zero-area source shape.
            Vtx carrier{};carrier.si=si;
            LV.vertices.resize(vertex_begin+6,carrier);
        }
        if (LV.vertices.size()==vertex_begin) {
            discard_primitive();
            continue;
        }
        if (SC.chart().x_scale!=::at1::camera::classic_x_scale && !viewport_space) {
            for (auto at=vertex_begin; at<LV.vertices.size(); ++at) LV.vertices[at].x=scene_project_x(LV.vertices[at].x);
        }
        if ((feedback || bank_copy) && primitive_kind==1 && !scene_feedback_target_edges(vertex_begin,r,full_surface)) {
            discard_primitive();
            continue;
        }
        if (unsigned(r.kind())>=2) scene_discrete_target_edges(vertex_begin,SC.chart().width,SC.chart().height,SC.chart().logical_w,SC.chart().logical_h);
        if(r.effect) {
            auto effect=std::make_shared<EffectRaster>();
            effect->geometry=r.effect;effect->indices=r.effect_vertices;effect->kind=r.kind();effect->origin=r.effect_origin;
            effect->source_scissor={s[10],s[11]};effect->width=SC.chart().width;effect->height=SC.chart().height;
            effect->logical_w=SC.chart().logical_w;effect->logical_h=SC.chart().logical_h;
            effect->x_scale=viewport_space ? 1.f : SC.chart().x_scale;
            effect->depth_origin=r.depth;effect->raw_depth=l.sloped_depth;
            effect->smooth=(s[0]&1u)!=0;effect->fixed_uv=(s[0]&16u)!=0;
            effect->cell_centers=surface_cell_centers;effect->feedback_edges=(feedback || bank_copy) && primitive_kind==1;
            effect->authored_vertices.assign(LV.vertices.begin()+vertex_begin,LV.vertices.end());
            effect->translation_base=!l.zwrite && !l.ztest && !l.two_pass && effect->prove_translation_base();
            LV.runs.back().effect=std::move(effect);
        }
        if (l.native_compose && !backdrop_draw) {
            // These are the vertices the shader actually consumes: display
            // projection and GS-cell edge adjustments have already run.
            // Compute both axes in one walk, scaling just the extrema.
            float lo[]{LV.vertices[vertex_begin].x, LV.vertices[vertex_begin].y};
            float hi[]{lo[0], lo[1]};
            bool finite = true;
            for (auto v = vertex_begin; v < LV.vertices.size(); ++v) {
                const auto &p = LV.vertices[v];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) { finite = false; break; }
                lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x);
                lo[1] = std::min(lo[1], p.y); hi[1] = std::max(hi[1], p.y);
            }
            std::uint32_t rect[4]{sc[0], sc[1], sc[2], sc[3]};
            bool empty = false, clipped = false;
            const double scale[]{double(SC.chart().width)/SC.chart().logical_w, double(SC.chart().height)/SC.chart().logical_h};
            const auto covered_axis=[&](float min,float max,unsigned axis) {
                // Keep one physical pixel for GPU transform and raster rounding.
                const auto lo_px=std::floor(min*scale[axis])-1.0;
                const auto hi_px=std::ceil(max*scale[axis])+1.0;
                const auto start=std::max(double(sc[axis]),lo_px);
                const auto end=std::min(double(sc[axis])+sc[axis+2],hi_px);
                return std::tuple{start,end,start!=lo_px || end!=hi_px};
            };
            // A retained effect can leave its authored footprint at the next
            // presentation. Its copy owns the full material scissor; endpoint
            // bounds never authorize culling or a smaller destination image.
            if (finite && !r.effect) {
                for (unsigned axis = 0; axis < 2; ++axis) {
                    const auto [start,end,axis_clipped]=covered_axis(lo[axis],hi[axis],axis);
                    clipped |= axis_clipped;
                    if (end <= start) { empty = true; break; }
                    rect[axis] = std::uint32_t(start);
                    rect[axis+2] = std::uint32_t(end-start);
                }
            }
            // The boxes can overlap even when a triangle misses a scissor
            // corner. Test SAT's triangle-edge axes only for clipped
            // triangles: the rectangle axes were checked above.
            if (clipped && !empty && finite && LV.vertices.size()-vertex_begin == 3) {
                const auto *v = LV.vertices.data()+vertex_begin;
                const auto cross = [](const Vtx &a, const Vtx &b, double x, double y) {
                    return (double(b.x)-a.x)*(y-a.y) - (double(b.y)-a.y)*(x-a.x);
                };
                const auto winding = cross(v[0],v[1],v[2].x,v[2].y);
                if (winding != 0) {
                    // Expand the scissor rather than shrink the triangle;
                    // preserve the same physical raster rounding allowance.
                    const double left = (double(sc[0])-1.0)/scale[0], right = (double(sc[0])+sc[2]+1.0)/scale[0];
                    const double top = (double(sc[1])-1.0)/scale[1], bottom = (double(sc[1])+sc[3]+1.0)/scale[1];
                    for (unsigned i = 0; i < 3; ++i) {
                        const auto &a = v[i], &z = v[(i+1)%3];
                        const double x = ((z.y > a.y) == (winding > 0)) ? left : right;
                        const double y = ((z.x > a.x) == (winding > 0)) ? bottom : top;
                        const auto farthest = cross(a,z,x,y);
                        if (winding > 0 ? farthest < 0 : farthest > 0) { empty = true; break; }
                    }
                }
            }
            if (empty && !dx) {
                discard_primitive();
                continue;
            }
            // Publication follows the preceding ordered draws and optional
            // frozen source, but precedes this draw. Each required plane uses
            // the same physical rectangle at the unchanged destination origin.
            if (copy_destination) {
                if (dx) {
                    shifted.copy=LV.ops.size();
                    const auto [left,right,clipped_x]=covered_axis(lo[0]+dx,hi[0]+dx,0);
                    const auto [top,bottom,clipped_y]=covered_axis(lo[1],hi[1],1);
                    if (left<right && top<bottom)
                        shifted.copy_rect={std::uint32_t(left),std::uint32_t(top),
                            std::uint32_t(right-left),std::uint32_t(bottom-top)};
                }
                auto &copy = push_op(LOp::Copy, SC.target().gen.get());
                copy.copy_exact_depth = scene_copy_exact_depth(l);
                copy.copy_color = !depth_snapshot_only;
                LV.runs.back().flat_z_compare_mask=finite ? flat_z32 ? ~0u : flat_narrow ? s[23] : 0u : 0u;
                LV.runs.back().flat_zero_depth=finite && compare_candidate && l.ztest==1 && r.depth==0;
                // Re-emitting a previous plane from this copy is legal only
                // with one physical sample owner per shape, not discrete cells
                // or effect geometry expanded into an arbitrary triangle list.
                if (!r.effect && l.two_pass && finite &&
                    copy.copy_color && copy.copy_exact_depth &&
                    ((triangle && LV.vertices.size()-vertex_begin==3) ||
                     (primitive_kind==1 && LV.vertices.size()-vertex_begin==6)))
                    LV.runs.back().snapshot_afail=(s[7]>>4)&3u;
                copy.snapshot_shape = !r.effect && fixed_placement && (triangle || primitive_kind==1);
                if (capture_snapshot_gate) {
                    // Batch portraits, batch party, wide-only, feedback, bank,
                    // replacement, this portrait, this party.
                    const unsigned gate=unsigned(!b.portraits.empty()) | (unsigned(!b.party.empty())<<1) |
                        (unsigned(b.wide_only)<<2) | (unsigned(feedback)<<3) | (unsigned(bank_copy!=nullptr)<<4) |
                        (unsigned(l.scene_rgba8)<<5) | (unsigned(portrait!=nullptr)<<6) |
                        (unsigned(part!=nullptr)<<7);
                    copy.snapshot_probe=static_cast<std::uint16_t>(primitive_kind | (gate<<2));
                }
                if (!empty) std::copy_n(rect,4,copy.rect);
            }
        }
        Run &run = LV.runs.back();
        if (!extend) pending_depth|=LV.vertices.size()>vertex_begin && run.look.zwrite;
        const auto count = triangle ? 3u : 6u;
        const bool split = run.look.two_pass;
        // Split discrete cells into ordered six-vertex shapes. The uint8
        // count format and per-shape two-pass blending must not wrap or batch
        // a whole long line into one replay unit.
        for (auto at=vertex_begin; at<LV.vertices.size(); at+=count) {
            if (split) run.counts.push_back(static_cast<std::uint8_t>(count));
            run.vertices += count;
            ++run.shapes;
        }
        if (i==b.actor_tip_ordinal && scene_dialogue.ticket.actor_tip && SC.on &&
            b.actor_tip_source==scene_dialogue.ticket.source && b.actor_tip_serial==scene_dialogue.ticket.serial &&
            b.actor_tip_slot==scene_dialogue.ticket.slot && LV.vertices.size()==vertex_begin+6 && primitive_kind==1 &&
            !feedback && !bank_copy) {
            scene_dialogue.actor_tip_first=vertex_begin;
            ++scene_dialogue.actor_tips;
        }
        // The ordinary full-clear search selected `first`, but only here do
        // we know that shape made it through admission and recorded a draw.
        // Bind only this batch's opening, never an already reopened target
        // or a clear at/after the original neighbour's ordinal.

        // Every full overwrite retires prior detail evidence. The opening
        // clear itself is a sprite, but only an exact solid overwrite can
        // independently qualify a classified wide scene with no other draws.
        if (overwrite) {
            SC.target().gen->pointer_author.reset();SC.target().gen->pointer_roster={};pointer_recorded.reset();
            SC.target().gen->dialogue_paint={};
            color_initialized = true;
            SC.target().gen->encounter_field=0;
            SC.target().gen->portrait_paint={};
            // Certify actual recorded solid color, not a background texture,
            // a planned clear that got refused, or merely the 16:9 setting.
            SC.target().wide_clear = SC.chart().widescreen && full_surface && !(s[0] & 2u);
            SC.target().triangles = SC.target().sprites = SC.target().canvases = SC.target().rgba8_draws = 0;
            rgba8_draws = 0;
        } else if (!ordinary || scene_attachment_writes(s).color) {
            SC.target().triangles += triangle;
            SC.target().sprites += !triangle;
        }
        if (!ordinary || scene_attachment_writes(s).color) {
            rgba8_draws += l.scene_rgba8;
        }
        // Match the passive, exact XYZ pair to the admitted source chart.
        // Culled/rewritten/shifted pieces do not authorize source hit bounds.
        if (!dx && primitive_kind==1 && LV.vertices.size()==vertex_begin+6 &&
            scene_attachment_writes(s).color && SC.chart().logical_w==640 && SC.chart().logical_h==448 &&
            !(s[10]&65535u) && (s[10]>>16)>=639 && !(s[11]&65535u) && (s[11]>>16)>=447) {
            for(unsigned n=0;n<b.pointer_parts.size() && n<pointer_recorded.size();++n) {
                const auto &p=b.pointer_parts[n];
                if (p.primitive==i && r.rectangle().origin[0]==float(int(p.source.actual&65535u)-1728*16)/16.f &&
                    r.rectangle().origin[1]==float(int((p.source.actual>>16)&65535u)-1824*16)/16.f)
                    pointer_recorded.set(n);
            }
        }
        if (dx && LV.vertices.size() - vertex_begin == shifted.x.size()) {
            // An authored slide can cross the drawable edge piece by piece.
            // Keep each piece in the roster even if its chosen placement is clipped.
            shifted.vertex = vertex_begin;
            shifted.run = LV.runs.size() - 1;
            shifted.draw = LV.ops.size(); // emit() appends this Draw, after the optional Copy
            if (w[41]&64u) {
                shifted.phase=std::size_t(si)*kHwSetup+47;
                shifted.sampling_phase=portrait_sampling_phase(dx,SC.target().gen->x_scale);
            }
            for (unsigned k = 0; k < shifted.x.size(); ++k) shifted.x[k] = LV.vertices[vertex_begin+k].x + dx;
            portraits.admit(shifted);
        }
        if (part && !portrait && !feedback && !bank_copy && !full_surface &&
            unsigned(r.kind())==1 && !b.wide_only && !l.zwrite &&
            scene_full_x_scissor(s[10]) && LV.vertices.size()-vertex_begin==6) {
            const auto fixed = [](float a) -> std::optional<int> {
                const auto q=a*party_coords::gs_units;
                if (!std::isfinite(q) || q<-65534 || q>65534 || int(q)!=q) return {};
                return int(q);
            };
            const auto x=r.rectangle().origin[0], y=r.rectangle().origin[1], w=r.rectangle().extent[0], h=r.rectangle().extent[1];
            const auto l=fixed(x), t=fixed(y), end_x=fixed(x+w), end_y=fixed(y+h);
            if (l && t && end_x && end_y && *l<*end_x && *t<*end_y) {
                PartyPiece piece{{*l,*t,*end_x,*end_y},LV.ops.size(),LV.runs.size()-1,vertex_begin};
                if (point_cells) piece.phase=std::size_t(si)*kHwSetup+47;
                if (copy_destination) piece.copy=LV.ops.size()-1;
                party.admit(piece);
            }
        }
        pending_backdrop |= backdrop_draw;
        if (LV.runs.size()==pending+1 && run.shapes==1) {
            // The first raster must cover the entire physical target without
            // reading old RGB. CT24 still owns only the three color channels.
            const bool fills_target=ordinary && !b.wide_only && !snapshot && !bank_copy &&
                full_surface && !l.ztest && !l.two_pass &&
                !sc[0] && !sc[1] && sc[2]==SC.chart().width && sc[3]==SC.chart().height && LV.vertices.size()==vertex_begin+6;
            if (fills_target && l.mask==15u)
                pending_color_overwrite=scene_full_opaque_rect(*SC.target().gen,r,s,0u);
            // The specialized vertex/fragment pair consumes only constant
            // byte RGB, flat Z and the previous alpha. Reject every material
            // variant that could require shading, coverage or composition.
            if (fills_target && l.mask==7u && l.zwrite && !l.blend && !l.native_compose &&
                !l.sloped_depth && !l.scene_rgba8 && !l.direct_color &&
                !l.premul && !l.fused_afail && !l.hardware_z && !l.live_exact_depth)
                pending_rgb_overwrite=scene_full_opaque_rect(*SC.target().gen,r,s,1u);
        }
        const bool motion_seed=!backdrop_draw && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy &&
            (s[3]==0u || s[3]==1u) && !s[4] && s[6]==SC.target().gen->surface_layout.depth_format && SC.target().depth &&
            s[0]==(512u|2048u) && (s[7]&((3u<<28)|(3u<<8)))==(1u<<8) && l.zwrite && !l.ztest;
        // A solid rect has one constant GS RGBA, irrespective of IIP. ABE
        // does not gate depth. It replaces RGB iff its actual equation is
        // (Cs-Cd)*As/128+Cd and this sprite has As==128 (TME/fog/tests off).
        const bool solid=ordinary && full_surface && primitive_kind==1 &&
            !feedback && !bank_copy && !l.ztest &&
            (s[3]==0u || s[3]==1u) && !(s[0]&(2u|4u|64u|128u|1024u|4096u|65536u)) &&
            !(s[7]&(3u<<28));
        const unsigned color_mask=s[3]==1u ? 7u : 15u, bits=s[3]==1u ? 0xffffffu : ~0u;
        const bool replaces_rgb=!(s[0]&8u) ||
            (((s[7]>>12)&255u)==0x44u && (r.rgba[1]>>24)==128u && (s[0]&2048u));
        const bool motion_solid=solid;
        const bool motion_reset_color=motion_solid && replaces_rgb && (l.mask&color_mask)==color_mask && !(s[4]&bits);
        const bool solid_depth=solid && l.zwrite && SC.target().depth && s[6]==SC.target().gen->surface_layout.depth_format && (s[7]&(3u<<8))==(1u<<8);
        const bool motion_reset_z=solid_depth;
        // A logical full rectangle extends over the entire physical plane
        // only on this chart. The emitted run must also cover the matching
        // physical scissor and execute the ordinary unconditional Z write.
        const bool full_exact_depth_write=solid_depth && SC.chart().x_scale==1.f && LV.vertices.size()==vertex_begin+6 &&
            !sc[0] && !sc[1] && sc[2]==SC.chart().width && sc[3]==SC.chart().height;
        emit(feedback,bank_copy,band); // source and destination bindings have independent ownership
        extendible_bank_end=external_triangles ? LV.ops.size() : 0;
        if (feedback && (w[41]&kSurfaceOnlySource) && !copy_destination && primitive_kind==1)
            scene_sprite_destination(r,full_surface,sc,LV.ops.back().rect,0);
        if (snapshot) {
            // Admission emits at most the frozen source and destination copy
            // for this draw. Other readers have their own ordered operations.
            const auto draw=LV.ops.size()-1;
            for (auto i=first_snapshot;i<draw;++i)
                LV.ops[i].snapshot_consumer_distance=static_cast<std::uint8_t>(draw-i);
        }
        if ((motion_solid || motion_seed || backdrop_draw || full_exact_depth_write) && !LV.ops.empty() &&
            LV.ops.back().kind==LOp::Draw && LV.ops.back().run_count==1) {
            auto &seed=LV.ops.back();
            seed.motion_seed=motion_seed;
            seed.full_exact_depth_write=full_exact_depth_write;
            seed.motion_full_solid=motion_solid;
            seed.motion_reset_color=motion_reset_color || motion_seed || bool(seed.motion_clear);
            seed.motion_reset_z=motion_reset_z || motion_seed || bool(seed.motion_clear);
            seed.picture_layout=authored_scene::layout.load(std::memory_order_acquire);
        }
    }
    if (LV.runs.size() != r0) {
        SC.target().rgba8_draws += rgba8_draws;
        emit(false);
    }
    // Publish shared depth only after recording the actual native writer.
    if (LV.runs.size()!=r0)publish_depth_write(wrote_depth);
    if (wrote_depth)publish_shared_depth();
    portraits.accepted = true;
    party.accepted = true;
    if (!b.pointer_parts.empty()) {
        auto &roster=SC.target().gen->pointer_roster;
        if (!effects.color || !b.pointer_ordinals_valid || b.pointer_parts.size()!=pointer_recorded.count()) roster.refused=true;
        else for (const auto &part:b.pointer_parts) {
            const auto &p=part.source;
            if (part.primitive>=b.primitives.size() || p.family!=at1::hud_source::Family::pointer_group ||
                p.frame!=b.input_source || p.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire)) {
                roster.refused=true;break;
            }
            roster.accept(p.frame,p.scene_invocation,p.epoch,p.reserved);
        }
    }
    // Commit only after every batch member has been admitted. The original
    // SceneFork stays on the tape on refusal, or if any operation was
    // inserted between the fork and the proven full-color draw.
    if (detach_backdrop && backdrop_at==fork_at+1) {
        auto &fork=LV.ops[fork_at];
        auto &draw=LV.ops[backdrop_at];
        if (fork.kind==LOp::SceneFork && draw.kind==LOp::Draw && fork.g==draw.g && fork.after==draw.after) {
            fork.kind=LOp::Absorbed;
            draw.clear_color=true; // do not clear the shared working depth
        }
    }

}
} // namespace ps2::renderer::gpu::hw
