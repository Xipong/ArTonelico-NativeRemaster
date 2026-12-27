// Resident world resources and ordered source geometry intake.
#include "source.hpp"
#include "at1_model_matrix.hpp"
#include <cmath>

namespace ps2::renderer::gpu::hw {
namespace live {

// Map models historically supplied the already composed HiP chart. A
// plain host P*V on the new typed view can move texture samples even on
// identical held poses. Match the author's VU grouping at every phase.
scene_source::Matrix model_camera_product(const scene_source::Camera &camera) noexcept {
    if(!scene_camera::map_model(camera))return scene_camera::multiply(camera.projection,camera.view);
    return at1_model_transform::compose_clip(camera.projection,camera.view);
}

struct SceneWork::WorldInstancePool : std::enable_shared_from_this<WorldInstancePool> {
    static constexpr std::size_t capacity=8;
    std::mutex mutex;
    std::array<std::unique_ptr<WorldInstance>,capacity> idle;
    std::size_t count{};
    std::uint64_t resource{},generation{};

    void recycle(std::unique_ptr<WorldInstance> instance,std::uint64_t lease_generation) noexcept {
        {
            const std::lock_guard lock(mutex);
            if(lease_generation==generation && count<idle.size())idle[count++]=std::move(instance);
        }
        // Resource owners can release other scene leases. Destruction must
        // happen outside the stash lock, including full/retired returns.
    }

    std::pair<std::shared_ptr<WorldInstance>,bool> acquire(std::uint64_t selected_resource) {
        std::unique_ptr<WorldInstance> instance;
        std::uint64_t lease_generation;
        {
            const std::lock_guard lock(mutex);
            // Only the current resource can return a live publication. A
            // replacement starts a new return lifetime before any old range
            // can retire, without invalidating unrelated instance pools.
            if(resource!=selected_resource) {resource=selected_resource;++generation;}
            lease_generation=generation;
            if(count)instance=std::move(idle[--count]);
        }
        const bool reused=bool(instance);
        if(!instance)instance=std::make_unique<WorldInstance>();
        auto release=[pool=weak_from_this(),lease_generation](WorldInstance *value) noexcept {
            if(const auto owner=pool.lock())owner->recycle(std::unique_ptr<WorldInstance>(value),lease_generation);
            else delete value;
        };
        return {std::shared_ptr<WorldInstance>(instance.release(),std::move(release)),reused};
    }

    void retire(const WorldRetirementLookup &lookup) {
        std::array<std::unique_ptr<WorldInstance>,capacity> retired;
        std::size_t retired_count{};
        {
            const std::lock_guard lock(mutex);
            // Replaced resources already have obsolete return lifetimes.
            // Retirement of another instance must not turn this instance's
            // entire live backlog into cold allocations.
            const auto selected=std::uint32_t(resource);
            if(lookup.contains(selected))++generation;
            for(std::size_t i=0;i<count;) {
                const auto address=std::uint32_t(idle[i]->source.object.resource);
                if(!lookup.contains(address)) {++i;continue;}
                retired[retired_count++]=std::move(idle[i]);
                if(i!=--count)idle[i]=std::move(idle[count]);
            }
        }
    }
};

} // namespace live
namespace internal {

std::pair<live::SceneBuffer,std::uint32_t> resident_world_material(const live::WorldMaterialWords &words) {
    using namespace live;
    if(world_material_device!=LV.ctx.device) {
        world_material_buffers.clear();world_material_cursor={};
        world_materials.reset();
        world_material_device=LV.ctx.device;
    }
    if(const auto found=world_material_buffers.find(words);found!=world_material_buffers.end())
        if(auto buffer=found->second.buffer.lock())return {std::move(buffer),found->second.words};
    const auto slice=world_materials.upload(LV.ctx.device,words);
    at1VkBufferAddRef(slice.buffer);
    auto buffer=SceneBuffer(slice.buffer,at1VkBufferRelease);
    const auto offset=static_cast<std::uint32_t>(slice.offset/sizeof(std::uint32_t));
    // New/revised material activation amortizes retirement. Unchanged
    // instance draws do not hash, allocate, or probe this index at all.
    for(unsigned i=0;i<8 && !world_material_buffers.empty();++i) {
        auto old=world_material_buffers.upper_bound(world_material_cursor);
        if(old==world_material_buffers.end())old=world_material_buffers.begin();
        world_material_cursor=old->first;
        if(old->second.buffer.expired())world_material_buffers.erase(old);
    }
    constexpr std::size_t key_limit=1024;
    if(world_material_buffers.size()>=key_limit) {
        auto victim=world_material_buffers.upper_bound(world_material_cursor);
        if(victim==world_material_buffers.end())victim=world_material_buffers.begin();
        world_material_cursor=victim->first;
        world_material_buffers.erase(victim); // instances/bindings retain their independent resource owners
    }
    world_material_buffers[words]={buffer,offset};
    return {std::move(buffer),offset};
}

scene_source::Vector world_matrix_vector(const scene_source::Matrix &matrix,const scene_source::Vector &v) {
    scene_source::Vector result;
    for(unsigned row=0;row<4;++row) {
        auto value=fp::mul(std::bit_cast<unsigned>(matrix[0][row]),std::bit_cast<unsigned>(v[0]));
        for(unsigned axis=1;axis<4;++axis)
            value=fp::add(value,fp::mul(std::bit_cast<unsigned>(matrix[axis][row]),std::bit_cast<unsigned>(v[axis])));
        result[row]=std::bit_cast<float>(value);
    }
    return result;
}

// Wider side planes alone can expose the end of a stage floor. Continue
// repeating STQ bands before rejecting clip planes, so both fully visible
// and clipped fans use the same positions and texture phase.
static void extend_tiled_floor(live::WorldUniform &state,const SceneWorldDraw &draw,const live::WorldMesh &mesh) {
    using R=SceneRasterState;
    const auto &geometry=*draw.object.geometry;
    const auto flags=draw.setup[R::draw_flags];
    if(geometry.count<4 || geometry.topology!=scene_source::WorldTopology::fan ||
       !(flags&R::texturing) || (flags&16u))return; // fixed UVs are in texels

    // Identify the band by its footprint. Subdividing an edge must not
    // change the continuation or move a shared boundary between bands.
    const auto &[lo,hi]=mesh.bounds;
    if(lo[0]==hi[0] || lo[2]==hi[2])return;
    std::array<unsigned,4> corners{};
    unsigned seen=0;
    for(unsigned i=0;i<geometry.count;++i) {
        const auto v=geometry.vertex(i);
        if(v.q!=1.f)return;
        const auto &p=v.local;
        if((p[0]!=lo[0] && p[0]!=hi[0]) || (p[2]!=lo[2] && p[2]!=hi[2]))continue;
        const unsigned k=unsigned(p[0]==hi[0])+2u*unsigned(p[2]==hi[2]);
        corners[k]=i;
        seen|=1u<<k;
    }
    if(seen!=15u)return;
    const auto a=geometry.vertex(corners[0]),b=geometry.vertex(corners[1]),d=geometry.vertex(corners[2]);
    // Only the lateral texture coordinate must repeat. The other may clamp.
    const unsigned axis=a.uv[0]==b.uv[0] ? 1u : 0u;
    const auto modes=draw.setup[R::test_blend_sample_modes];
    auto &uv=state.uv_transform;
    if(((modes>>(24+2*axis))&3u) || std::abs((b.uv[axis]-a.uv[axis])*uv[axis])<2.f)return;
    for(unsigned i=0;i<geometry.count;++i) {
        const auto v=geometry.vertex(i);
        const float x=(v.local[0]-lo[0])/(hi[0]-lo[0]),z=(v.local[2]-lo[2])/(hi[2]-lo[2]);
        if((x>0 && x<1 && z>0 && z<1) ||
           std::abs(v.local[1]-std::lerp(a.local[1],d.local[1],z))>1e-5f ||
           std::abs(v.uv[axis]-std::lerp(a.uv[axis],b.uv[axis],x))>1e-5f ||
           std::abs(v.uv[1-axis]-std::lerp(a.uv[1-axis],d.uv[1-axis],z))>1e-5f)return;
    }

    const float factor=1.f/state.rect[3];
    const float offset=(1.f-factor)*(a.local[0]+b.local[0])*.5f;
    for(unsigned row=0;row<4;++row) {
        state.model[3][row]+=offset*state.model[0][row];
        state.model[0][row]*=factor;
    }
    uv[axis+2]+=(1.f-factor)*uv[axis]*(a.uv[axis]+b.uv[axis])*.5f;
    uv[axis]*=factor;
}

live::WorldDrawParameters world_uniform(const SceneWorldDraw &draw,const live::SampledWorld &sample,
        const live::Gen &target,const live::WorldMesh &mesh,
        const live::WorldSkinPrefix *prefix) {
    const auto &object=draw.object;
    const auto &pose=sample.pose;
    const auto &camera=sample.camera;
    const bool uses_prefix=prefix && prefix->present();
    live::WorldDrawParameters state;
    world_position_uniform(state,draw,pose,target);
    for (unsigned i=0;i<3;++i) state.billboard[i]=pose.billboard[i];
    state.billboard[3]=pose.anchor;
    if(object.space==scene_source::WorldSpace::particle) {
        state.billboard[0]=pose.particle.extent_rotation;
        state.billboard[1]=pose.particle.translation;
        state.particle_camera={pose.particle.camera_transform==live::world_chart_identity ? camera.view :
            world_matrix_product(camera.view,pose.particle.camera_transform),camera.projection};
    }
    state.xy_kind[2]=float((mesh.remapped_triangles ? 256u : 0u) |
        (unsigned(object.geometry->topology)<<5) | (uses_prefix ? 2u : 0u) |
        (object.space==scene_source::WorldSpace::particle ? 4u :
         object.space==scene_source::WorldSpace::world ? 1u : 0u));
    for (unsigned i=0;i<4;++i) state.tint[i]=float((pose.tint>>(8*i))&255u)/128.f;
    state.uv_transform=pose.uv_transform;
    // The raster opens the entire aperture even when SCISSOR.X1 extends
    // past the last logical pixel. Use the same rule for its sky panels.
    const bool extend=sample.author.panorama_edge!=scene_source::PanoramaEdge::none && target.widescreen && target.x_scale<1.f &&
        target.logical_w==640 && draw.setup[SceneRasterState::target_width]==target.logical_w &&
        live::scene_full_x_scissor(draw.setup[SceneRasterState::scissor_x],target.logical_w) &&
        object.geometry->topology==scene_source::WorldTopology::fan && object.geometry->count==4;
    state.parameters[0]=pose.fog/255.f;
    state.parameters[2]=extend ? float(sample.author.panorama_edge) : 0.f;
    state.source_count=mesh.source_count;
    // GPU addresses are bound only when this state is uploaded. CPU proofs
    // and pose caches must not depend on whether another frame admitted it.
    // These are properties of the immutable local pose, not of its camera.
    // Camera motion therefore never invalidates this certification or slice.
    if(!object.program && object.space!=scene_source::WorldSpace::particle && !extend && !pose.floor_plane_count) {
        const auto &identity=live::world_chart_identity;
        if(object.space==scene_source::WorldSpace::world &&
           !std::memcmp(state.model.data(),identity.data(),3*sizeof(scene_source::Vector))) {
            state.xy_kind[2]+=float(live::world_model_axes_bit);
            if(!std::memcmp(&state.model,&identity,sizeof(identity)))
                state.xy_kind[2]+=float(live::world_model_identity_bit);
        } else if(object.space==scene_source::WorldSpace::billboard &&
                  !std::memcmp(state.billboard.data(),identity.data(),3*sizeof(scene_source::Vector)))
            state.xy_kind[2]+=float(live::world_billboard_axes_bit);
    }
    if (sample.author.source.version==scene_source::qmap_version && object.space==scene_source::WorldSpace::billboard &&
        !object.program && !pose.floor_plane_count) {
        if (mesh.unit_w && mesh.finite_depth_positions && std::memcmp(&state.model,&live::world_chart_identity,sizeof state.model)==0)
            state.xy_kind[2]+=8.f;
        if (mesh.uniform_rgba) {
            state.xy_kind[2]+=16.f;
            state.floor_info[2]=object.geometry->vertex(0).rgba;
        }
    }
    if (pose.floor_plane_count) {
        if(target.widescreen && target.x_scale>0.f && target.x_scale<1.f && mesh.unit_w)
            extend_tiled_floor(state,draw,mesh);
        state.floor_info[1]=object.geometry->count;
        for (unsigned i=0;i<pose.floor_plane_count;++i) {
            const auto &p=pose.floor_planes[i];
            // Prove the entire immutable AABB is inside, with a conservative
            // error margin for the model transform. Only intersecting or
            // unproven planes need the GPU polygon clipping path.
            double low=p[3],magnitude=std::abs(double(p[3]));
            for (unsigned col=0;col<4;++col) {
                double coefficient=0,absolute=0;
                for (unsigned row=0;row<3;++row) {
                    const double term=double(p[row])*state.model[col][row];
                    coefficient+=term;absolute+=std::abs(term);
                }
                const double a=col==3 ? 1. : mesh.bounds[0][col],b=col==3 ? 1. : mesh.bounds[1][col];
                low+=std::min(coefficient*a,coefficient*b);
                magnitude+=absolute*std::max(std::abs(a),std::abs(b));
            }
            if (!mesh.unit_w || !(low>magnitude*0x1p-16+0x1p-20))
                state.floor_planes[state.floor_info[0]++]=p;
        }
    }
    return state;
}

live::WorldParameters upload_world_parameters(const live::WorldUniform &state) {
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=live::world_parameters.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    at1VkBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

live::WorldFloorClip &world_floor_clip(const live::WorldMesh &mesh,const live::WorldDrawParameters &state) {
    using namespace live;
    auto &own=mesh.floor_clip;
    if(own && own->matches(state)) return *own;

    const tail_trace::Scope measure("world-visual-floor-clip",
        tail_trace::source_frame,state.floor_info[1],state.floor_info[0]);
    FloorPolygon polygon{},next{};
    unsigned count=state.floor_info[1];
    for(unsigned i=0;i<count;++i) {
        const auto &vertex=mesh.source->vertex(i);
        auto &corner=polygon[i];
        // Match the source shader's column multiply and ordered additions.
        for(unsigned row=0;row<4;++row) {
            float sum=state.model[0][row]*vertex.local[0];
            for(unsigned axis=1;axis<4;++axis) sum+=state.model[axis][row]*vertex.local[axis];
            corner.position[row]=sum;
        }
        corner.stq={vertex.uv[0],vertex.uv[1],vertex.q,vertex.uv_w};
    }
    const auto plane_count=state.floor_info[0];
    for(unsigned i=0;i<plane_count && count>=3;++i) {
        const auto &plane=state.floor_planes[i];
        const auto distance=[&](const FloorCorner &corner) {
            const auto &p=corner.position;
            return ((plane[0]*p[0]+plane[1]*p[1])+plane[2]*p[2])+plane[3];
        };
        unsigned used=0;
        auto a=polygon[count-1];
        auto da=distance(a);
        for(unsigned j=0;j<count;++j) {
            const auto &b=polygon[j];
            const auto db=distance(b);
            // The plane owns its exact endpoints. Interpolate only strict
            // crossings, always from the inside endpoint: adjacent fans
            // traverse a shared edge in opposite directions, but must snap
            // the same position and texture coordinates after clipping.
            const bool entering=da<0.f && db>0.f;
            if((entering || (da>0.f && db<0.f)) && used<next.size()) {
                const auto &inside=entering ? b : a;
                const auto &outside=entering ? a : b;
                const auto t=entering ? db/(db-da) : da/(da-db);
                auto &out=next[used++];
                for(unsigned channel=0;channel<4;++channel) {
                    out.position[channel]=std::lerp(inside.position[channel],outside.position[channel],t);
                    out.stq[channel]=std::lerp(inside.stq[channel],outside.stq[channel],t);
                }
            }
            if(db>=0.f && used<next.size()) next[used++]=b;
            a=b;da=db;
        }
        std::copy_n(next.begin(),used,polygon.begin());
        if(used<count) std::fill(polygon.begin()+used,polygon.begin()+count,FloorCorner{});
        count=used;
    }

    WorldParameters corners;
    if(count>=3) {
        const auto slice=world_floor_polygons.upload(LV.ctx.device,std::bit_cast<FloorPolygonWords>(polygon));
        at1VkBufferAddRef(slice.buffer);
        corners={slice,SceneBuffer(slice.buffer,at1VkBufferRelease)};
    }
    if(!own) own=std::make_unique<WorldFloorClip>();
    own->model=state.model;
    own->planes=state.floor_planes;
    own->plane_count=plane_count;
    own->count=count;
    own->polygon=std::move(corners);
    return *own;
}

std::optional<live::WorldUniform> project_panorama(const live::WorldDrawParameters &state,
        const scene_source::WorldDraw &draw,const scene_source::Camera &camera,const live::WorldMesh &mesh) {
    if(!state.parameters[2] || state.floor_info[0] || !mesh.uniform_rgba || draw.program ||
       draw.space!=scene_source::WorldSpace::billboard)return {};
    auto basis=state.billboard;
    basis[3]=world_matrix_vector(camera.view,basis[3]);
    const auto chart=world_matrix_product(camera.projection,basis);
    live::WorldUniform packed=state;
    const bool transformed=state.model!=live::world_chart_identity;
    for(unsigned i=0;i<4;++i) {
        auto local=draw.geometry->vertex(i).local;
        if(transformed)local=world_matrix_vector(state.model,local);
        const auto clip=std::bit_cast<std::array<unsigned,4>>(world_matrix_vector(chart,local));
        const auto w=std::bit_cast<float>(clip[3]);
        if(!(w>=1.f && w<2147483648.f))return {};
        const auto inverse=fp::div(fp::kOne,clip[3]).value;
        auto &corner=packed.billboard[i];
        for(unsigned axis=0;axis<2;++axis) {
            const auto code=fp::to_fixed(fp::mul(clip[axis],inverse),4);
            if(code>65535u)return {};
            corner[axis]=(float(code)-state.xy_kind[axis])/16.f;
        }
        const auto depth=std::bit_cast<int>(fp::to_fixed(fp::mul(clip[2],inverse),0));
        if(depth<0 || depth>0xffffff)return {};
        corner[2]=float(depth);
        corner[3]=1.f/std::trunc(w);
    }
    const auto &[a,b,c,d]=packed.billboard;
    if(!(a[0]<b[0] && a[1]<d[1] && a[0]==d[0] && b[0]==c[0] && a[1]==b[1] && c[1]==d[1]) ||
       a[2]!=b[2] || a[2]!=c[2] || a[2]!=d[2])return {};
    const float width=state.rect[0],apron=width*.5f*(1.f/state.rect[3]-1.f);
    const bool right=state.parameters[2]==float(scene_source::PanoramaEdge::right);
    const bool extend=right ? b[0]>=width && b[0]<width+apron : a[0]<=0.f && a[0]>-apron;
    // Negative selectors carry projected native panels. -3 has no extension.
    packed.parameters[2]=extend ? -state.parameters[2] : -3.f;
    return packed;
}

live::WorldUniform pack_world_particle_parameters(const live::WorldDrawParameters &state) {
    // Preserve the authored particle chart and rounding on dirty poses.
    live::WorldUniform packed=state;
    const auto &camera=state.particle_camera;
    const scene_source::Matrix translation{{{1,0,0,0},{0,1,0,0},{0,0,1,0},state.billboard[1]}};
    packed.model=world_matrix_product(world_matrix_product(world_matrix_product(camera.projection,camera.view),
                                       translation),state.model);
    // A particle has one projected anchor and four signed corners for the
    // entire draw. Pack them into its existing billboard uniform once per pose.
    const auto clip=std::bit_cast<std::array<unsigned,4>>(world_matrix_vector(packed.model,state.billboard[3]));
    const auto ex=fp::exponent(clip[3]);
    // Retain the particle divider's exact power-of-two and zero encodings.
    const auto inverse=ex && fp::mantissa(clip[3])==0x800000u ?
        ((clip[3]&fp::kSign)|((254u-ex)<<23u)) : fp::div(fp::kOne,clip[3]).value;
    const auto x=fp::mul(clip[0],inverse),y=fp::mul(clip[1],inverse),z=fp::mul(clip[2],inverse);
    const auto size=std::bit_cast<std::array<unsigned,4>>(state.billboard[0]);
    const auto hx=fp::mul(size[0],inverse),hy=fp::mul(size[1],inverse);
    unsigned cx=hx,cy=hy,sx=0,sy=0,status=0;
    const bool rotated=state.xy_kind[3]!=1.f;
    if(rotated) {
        cx=fp::ee::mul(status,size[2],hx); cy=fp::ee::mul(status,size[2],hy);
        sx=fp::ee::mul(status,size[3],hx); sy=fp::ee::mul(status,size[3],hy);
    }
    for(unsigned corner=0;corner<4;++corner) {
        auto dx=cx^((corner&1u) ? 0u : fp::kSign);
        auto dy=cy^((corner&2u) ? 0u : fp::kSign);
        if(rotated) {
            dx=fp::add(dx,sy^((corner&2u) ? fp::kSign : 0u));
            dy=fp::add(sx^((corner&1u) ? 0u : fp::kSign),dy);
        }
        packed.billboard[corner]=std::bit_cast<scene_source::Vector>(
            std::array{fp::add(x,dx),fp::add(y,dy),z,fp::kOne});
    }
    return packed;
}

const live::WorldCameraLease *world_camera_parameters(const scene_source::Camera &camera,
        const live::WorldUniform &pose,bool share_charts) {
    using namespace live;
    const auto kind=unsigned(pose.xy_kind[2]);
    // Share at most two projected billboard bases per camera: canonical
    // axes and the camera's own axes. Arbitrary per-instance rotations use
    // the object chart or the shader, rather than polluting this cache.
    const bool alternate=share_charts && !(kind&(1u|4u|world_billboard_axes_bit)) &&
        !pose.parameters[2] && !pose.floor_info[1] &&
        !std::memcmp(pose.billboard.data(),camera.axes.data(),sizeof(camera.axes));
    const auto matches=[&](const WorldCameraLease &lease) {
        return lease.group && lease.share_charts==share_charts && lease.alternate_axes==alternate &&
            !std::memcmp(&lease.state.view,&camera.view,sizeof(camera.view)) &&
            !std::memcmp(&lease.state.projection,&camera.projection,sizeof(camera.projection)) &&
            (!alternate || !std::memcmp(&lease.axes,&camera.axes,sizeof(camera.axes)));
    };
    if (const auto &recent=world_camera_leases[last_world_camera]; matches(recent))
        return &recent;
    for (unsigned i=0;i<world_camera_leases.size();++i) {
        const auto &lease=world_camera_leases[i];
        if(matches(lease)) { last_world_camera=i; return &lease; }
    }
    const WorldCameraUniform state{camera.view,camera.projection};
    WorldRasterCameraUniform raster{state};
    if(share_charts) {
        // Match the exact shader grouping P*(V*I), including signed zero.
        // Never substitute (P*V)*M for an arbitrary model matrix.
        RigidTriangleChart view,projection;
        if(const auto *basis=view.sample(camera.view,world_chart_identity))
            if(const auto *chart=projection.sample(camera.projection,*basis)) {
                raster.identity_chart=*chart;
                raster.flags[0]|=camera_world_chart_bit;
            }
        auto basis=world_chart_identity;
        if(alternate)std::copy(camera.axes.begin(),camera.axes.end(),basis.begin());
        if(const auto *projected=projection.sample(camera.projection,basis)) {
            std::copy_n(projected->begin(),3,raster.projected_axes.begin());
            raster.flags[0]|=camera_billboard_chart_bit|(alternate ? camera_alternate_axes_bit : 0u);
        }
    }
    using Words=std::array<std::uint32_t,sizeof(raster)/sizeof(std::uint32_t)>;
    const auto slice=world_cameras.upload(g_gpu.ctx->device,std::bit_cast<Words>(raster));
    auto page=std::ranges::find_if(world_camera_leases,[&](const auto &lease) {
        return lease.group && lease.slice.buffer==slice.buffer;
    });
    auto group=page==world_camera_leases.end() ? nullptr : page->group;
    if(!group) {
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding=2;entry.buffer=slice.buffer;entry.size=sizeof(raster);
        const auto binding=make_group(g_gpu.ctx->device,g_gpu.world_camera_layout,{&entry,1});
        if(!binding)return nullptr;
        group={binding,at1VkDescriptorSetRelease};
    }
    const auto slot=next_world_camera;
    auto &lease=world_camera_leases[slot];
    lease={state,slice,std::move(group),alternate ? camera.axes : scene_source::Basis{},
           raster.flags[0],share_charts,alternate};
    last_world_camera=slot;
    next_world_camera=(slot+1)%world_camera_leases.size();
    return &lease;
}

live::WorldModelUniform world_model_uniform(const scene_source::WorldModelSample &source,
        std::optional<std::int64_t> raster_time,live::SampledModelCamera *camera) {
    if(!source.program)return {};
    const auto &p=*source.program;
    live::WorldModelUniform result{{p.program,1,0,0},p.camera,source.normal ? *source.normal : p.normal_matrix(),
        p.eye,p.fog,p.clip,p.color,p.coefficients,p.lights,p.light_color,source.skin ? *source.skin : p.blend()};
    if(source.camera) {
        result.camera=camera ? camera->get(*source.camera) :
            live::model_camera_product(*source.camera);
        // Only the gloss programs read the camera position here. The UV
        // programs use the same authored field for their texture offset.
        if (p.program==3 || p.program==4) result.eye=source.camera->eye;
    }
    if(p.uv) {
        const auto value=std::dynamic_pointer_cast<const live::WorldUvResident>(p.uv->resident());
        const auto endpoint=p.uv->endpoint();
        // A captured number or an authored literal already supplies the two
        // exact vertex operands. Put them in the sampled model uniform once.
        // Vertex-produced values can depend on this sample's camera or skin.
        if (raster_time && value && value->device==live::LV.ctx.device && endpoint &&
            (!value->sampled_source || value->sampled_source->kind==scene_source::WorldUvExpression::Kind::constant)) {
            const auto &expression=value->sampled_source;
            const auto words=expression && expression->literal_animation ?
                visual_state::sample_uv_literal(expression->literal_animation,*raster_time) : *endpoint;
            result.eye[0]=scene_source::uv_endpoint::number(words[0]);
            result.eye[1]=scene_source::uv_endpoint::number(words[1]);
            result.eye[3]=0;
        } else if(value || raster_time) {
            // An unresolved expression is bound by the consuming encoder.
            result.info[2]=value ? unsigned(value->value.slice.offset/16) : 0;
            result.info[3]=0x80000000u|result.info[2];result.eye[3]=0;
        }
    }
    return result;
}

live::WorldParameters upload_world_model(const live::WorldModelUniform &state) {
    using Words=std::array<std::uint32_t,sizeof(state)/sizeof(std::uint32_t)>;
    const auto slice=live::world_models.upload(g_gpu.ctx->device,std::bit_cast<Words>(state));
    at1VkBufferAddRef(slice.buffer);
    return {slice,live::SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

NativeBufferSlice world_source_program(const live::WorldInstance &node,const live::WorldModelUniform &state) {
    // UV numbers may contain an encoder's dynamic offset even when their
    // current bytes equal the source. Never publish that binding as resident.
    if (!node.program || (node.source.object.program && node.source.object.program->uv) ||
        (&state!=&node.program->state && state!=node.program->state)) return {};
    if (!node.program->uniform) node.program->uniform=upload_world_model(node.program->state);
    return node.program->uniform.slice;
}

std::shared_ptr<const live::WorldProgram> source_world_program(const scene_source::WorldDraw &source,
        const std::shared_ptr<const live::WorldProgram> &prior) {
    using namespace live;
    if(!source.program) {
        if(!field_model_parameters)field_model_parameters=std::make_shared<const WorldProgram>(WorldModelUniform{});
        return field_model_parameters;
    }
    // Consecutive parts of one authored model share its coefficients and
    // camera. Expand that immutable value once, then let all parts retain the
    // same late-uploaded slice. Weak owners cannot keep an old scene alive.
    // UV values can change behind their source lease and still evaluate at
    // every publication. A virtual joint is observed before cache lookup, so
    // even a revised numeric normal cannot reuse a stale program.
    struct Recent {
        At1VkDevice device{};
        std::weak_ptr<const scene_source::WorldModelState> author;
        const scene_source::WorldModelState *identity{};
        std::weak_ptr<const WorldProgram> value;
        WorldCameraUniform camera;
        scene_source::Matrix normal;
        scene_source::Vector eye{};
        bool camera_driven{},map{};
    };
    static Recent recent;
    const auto &author=source.program;
    const auto &camera=source.source.camera;
    const bool immutable=!author->uv;
    const auto *normal=author->joint ? &author->normal_matrix() : nullptr;
    const bool camera_driven=source.has_visual_camera();
    const bool eye=camera_driven && (author->program==3 || author->program==4);
    if(immutable && recent.device==LV.ctx.device && recent.identity==author.get() &&
       !recent.author.owner_before(author) && !author.owner_before(recent.author) &&
       recent.camera_driven==camera_driven &&
       (!normal || !std::memcmp(&recent.normal,normal,sizeof(*normal))) &&
       (!camera_driven || (recent.map==scene_camera::map_model(camera) &&
                          !std::memcmp(&recent.camera.view,&camera.view,sizeof(camera.view)) &&
                          !std::memcmp(&recent.camera.projection,&camera.projection,sizeof(camera.projection)))) &&
       (!eye || !std::memcmp(&recent.eye,&camera.eye,sizeof(camera.eye)))) {
        if(auto value=recent.value.lock())return value;
    }
    // Different models can select the same numerical view during map
    // publication. The camera product has no resource or device ownership.
    static SampledModelCamera model_camera;
    scene_source::WorldModelSample sample{source,camera};
    sample.normal=normal;
    const auto state=world_model_uniform(sample,{},&model_camera);
    auto value=prior && prior->state==state ? prior : std::make_shared<const WorldProgram>(state);
    if(immutable) {
        recent.device=LV.ctx.device;recent.author=author;recent.identity=author.get();recent.value=value;
        recent.camera_driven=camera_driven;
        if(normal)recent.normal=*normal;
        if(camera_driven) {
            recent.map=scene_camera::map_model(camera);
            recent.camera={camera.view,camera.projection};
        }
        if(eye)recent.eye=camera.eye;
    }
    return value;
}

std::shared_ptr<const live::WorldImage> resident_world_image(const SceneWorldDraw &draw) {
    using namespace live;
    const auto &source=draw.replacement;
    if(!source)return {};
    const SceneWork::WorldImageKey key{reinterpret_cast<std::uintptr_t>(source.image.get()),source.descriptor,
        source.image->format==3 && replacement_requires_exact_alpha(draw.setup.data())};
    if(auto it=LV.world_images.find(key);it!=LV.world_images.end()) {
        if(auto image=it->second.lock())return image;
        LV.world_images.erase(it);
    }
    // Sweep expired entries incrementally on cold admission only. A retained
    // material can still sample an older replacement at its own coordinates.
    for(unsigned i=0;i<8 && !LV.world_images.empty();++i) {
        auto old=LV.world_images.upper_bound(LV.world_image_cursor);
        if(old==LV.world_images.end())old=LV.world_images.begin();
        LV.world_image_cursor=old->first;
        if(old->second.expired())LV.world_images.erase(old);
    }
    if(!scene_replacement_payload(source))
        throw std::runtime_error("Invalid resident world replacement image");
    auto image=std::make_shared<WorldImage>();
    image->source=source;
    image->exact_alpha=key.exact_alpha;
    LV.world_images.emplace(key,image);
    return image;
}

std::shared_ptr<const live::WorldMesh> resident_mesh(
        const std::shared_ptr<const scene_source::WorldGeometry> &geometry) {
    using namespace live;
    if(!geometry || !scene_source::valid_lease(*geometry))
        throw std::runtime_error("Invalid resident World geometry lease");
    const tail_trace::Scope prepare("world-mesh-prepare",tail_trace::source_frame+1,geometry->count);
    auto mesh=std::make_shared<WorldMesh>();
    mesh->source=geometry;
    mesh->line_clip=WorldLineClip(*geometry);
    mesh->packing=std::make_unique<WorldMeshPack>(*geometry);
    static_cast<WorldMeshTraits &>(*mesh)=mesh->packing->traits;
    mesh->count=mesh->packing->vertex_count();
    return mesh;
}

void admit_world_geometry(const live::WorldInstance &node,At1VkEncoder encoder) {
    node.mesh->admit(live::LV.ctx.device,encoder);
    if(node.skin_prefix)node.skin_prefix->admit(live::LV.ctx.device,encoder);
}

live::WorldUniform bind_world_geometry(live::WorldUniform state,const live::WorldInstance &node) {
    state.floor_info[3]=node.mesh->local_words;
    // The same word carries Qmap constant RGBA or clipped-floor vertices on
    // those routes. Only the skinned model interprets it as a prefix offset.
    if((unsigned(state.xy_kind[2])&2u) && !state.floor_info[0]) {
        assert(node.skin_prefix && node.skin_prefix->storage);
        state.floor_info[2]=node.skin_prefix->first_vec4;
    }
    return state;
}
} // namespace internal

void live::WorldMesh::admit(At1VkDevice device,At1VkEncoder encoder,bool raster) const {
    if(!storage) {
        world_geometry_pages.make_room(device,packing->size());
        auto reservation=world_geometry_pages.reserve(packing->size());
        packing->pack(reservation.words);
        local_words=reservation.first_word;
        initialization=std::move(reservation.initialization);
        storage=std::move(reservation.storage);
    }
    WorldGeometryReads::use(initialization,encoder);
    if(raster && !indices) {
        const auto pattern=world_index_pattern(source->topology);
        auto &stream=world_index_streams[static_cast<unsigned>(pattern)];
        if(count>stream.capacity) {
            const auto capacity=std::bit_ceil(count);
            std::vector<std::uint32_t> values(capacity);
            for(unsigned i=0;i<capacity;++i)values[i]=world_source_index(pattern,i);
            auto buffer=internal::resident_buffer(std::span<const std::uint32_t>(values),
                At1VkBufferUsage_Vertex,"world topology indices");
            stream.buffer=std::move(buffer);
            stream.capacity=capacity;
        }
        indices=stream.buffer;
    }
}

void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue> value) {
    if(!value)throw std::runtime_error("Missing native UV value");
    live::push_op(live::LOp::WorldUv,nullptr).world_uv=std::move(value);
}

void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired) {
    const WorldRetirements batch{begin,bytes,retired};
    scene_world_retire(WorldRetirementLookup{batch});
}

void scene_world_retire(const WorldRetirementLookup &lookup) {
    const auto &batch=lookup.ordered();
    if(batch.ranges().empty())return;
    const auto retire=[&](live::OwnedScene::World &world) {
        const auto &source=world.object->source.object;
        const auto resource=std::uint32_t(source.resource),instance=std::uint32_t(source.instance);
        if(!batch.covers(resource) && !batch.covers(instance))return;
        for(const auto &range:batch.ranges()) {
            const auto time=range.retired;
            if(!time.epoch || time.time_ns<0 || !(range.contains(resource) || range.contains(instance)))continue;
            if(!world.lifetime)world.initialize_lifetime();
            auto &life=*world.lifetime;
            if(!life.epoch || life.epoch==time.epoch)life.retire(time.time_ns,true);
        }
    };
    for(auto &[key,entry]:live::LV.visual_roster)retire(entry.world);
    // A birth and death can both reach the renderer before the next
    // selected surface publication. Stamp that admission slot as well.
    for(const auto &scene:live::LV.visual_compositions)
        for(auto &action:scene->actions)
            if(auto *world=std::get_if<live::OwnedScene::World>(&action))retire(*world);
    live::LV.world_resources.erase_if([&](const auto &key) {
        return lookup.contains(std::uint32_t(key.resource));
    });
    live::LV.world_states.retire(lookup);
}

void live::SceneWork::WorldPublications::retire(const WorldRetirementLookup &lookup) {
    // Rehash preserves references, erasure does not. Drop all successor
    // links in the same walk that retires pooled instances.
    last=nullptr;
    if(!retirement_pages.may_touch(lookup))return;
    std::erase_if(entries,[&](const auto &entry) {
        return lookup.contains(std::uint32_t(entry.second.resource)) ||
            lookup.contains(std::uint32_t(entry.first.second));
    });
    // Drop retired idle resources and reject later returns from the old
    // lifetime. Captured readers keep their independent immutable leases.
    for(auto &[key,state]:entries) {
        state.following=nullptr;
        if(state.instances)state.instances->retire(lookup);
    }
}

void scene_physical_scissor(const std::uint32_t *s,std::uint32_t *sc,bool source_right_edge) {
    using namespace live;
        const auto axis=[&](std::uint32_t a,std::uint32_t n,std::uint32_t pixels,std::uint32_t *xy,std::uint32_t *wh) {
            *xy=scene_edge(std::min(a&65535u,n),pixels,n);
            const auto end=scene_edge(std::min((a>>16)+1u,n),pixels,n);*wh=end>*xy ? end-*xy : 0;
        };
        if(SC.chart().x_scale==::at1::camera::classic_x_scale) axis(s[10],SC.chart().logical_w,SC.chart().width,sc,sc+2);
        else if(scene_full_x_scissor(s[10])) {
            sc[0]=0;
            const auto end=source_right_edge ? scene_x_edge(float(SC.chart().logical_w)) : SC.chart().width;
            sc[2]=end>sc[0] ? end-sc[0] : 0;
        }
        else {sc[0]=scene_x_edge(float(s[10]&65535u));const auto end=scene_x_edge(float((s[10]>>16)+1u));sc[2]=end>sc[0] ? end-sc[0] : 0;}
        axis(s[11],SC.chart().logical_h,SC.chart().height,sc+1,sc+3);
}

// Classify a pooled instance's next publication against the draw it still
// owns. That draw keeps its leases alive, so an equal address is the same
// immutable source. Only particles bake view and projection into the pose.
// Other draws read camera observations from the current execution.
static unsigned world_publication_changes(const live::WorldInstance &node,const SceneWorldDraw &draw,
        const decltype(live::WorldInstance::mesh) &mesh,const decltype(live::WorldInstance::skin_prefix) &skin_prefix,
        const live::WorldMaterial *material,const decltype(live::WorldInstance::sampled_surface) &surface,
        const live::WorldModelUniform &program,const std::array<std::uint32_t,4> &scissor) {
    using Change=live::WorldDrawPreparation::Change;
    const auto same=[](const auto &a,const auto &b) {
        static_assert(std::is_trivially_copyable_v<std::remove_cvref_t<decltype(a)>>);
        return !std::memcmp(&a,&b,sizeof a);
    };
    const auto &old=node.source;
    const auto &p=old.object,&q=draw.object;
    const auto &c=p.source.camera,&d=q.source.camera;
    // A replacement rigid program changes the shader constants, but the
    // local chart depends only on program presence and skin animation.
    const bool motion=p.program==q.program || (p.program && q.program && p.program->skin==q.program->skin);
    const bool pose=same(static_cast<const scene_source::WorldPose &>(p),static_cast<const scene_source::WorldPose &>(q)) &&
        motion && p.actor_opacity==q.actor_opacity && p.actor_local_revision==q.actor_local_revision &&
        p.visual==q.visual && p.placement_visual==q.placement_visual && p.animation==q.animation &&
        p.animation_joint==q.animation_joint && p.visual_updates==q.visual_updates && p.placement_updates==q.placement_updates &&
        // The canonical mesh below already certifies all ordered vertex and
        // guard inputs; a lazy snapshot's address is not another pose input.
        p.resource==q.resource && p.space==q.space && p.panorama_edge==q.panorama_edge &&
        p.source.version==q.source.version && p.source.kind==q.source.kind && same(p.source.local,q.source.local) &&
        (q.space!=scene_source::WorldSpace::particle || (same(c.view,d.view) && same(c.projection,d.projection))) &&
        old.xy_offset==draw.xy_offset && node.mesh==mesh && node.skin_prefix==skin_prefix &&
        (q.panorama_edge==scene_source::PanoramaEdge::none ||
            (old.setup[2]==draw.setup[2] && old.setup[10]==draw.setup[10]));
    const auto &s=node.sampled_surface;
    const bool sampled=s.color==surface.color && s.owner==surface.owner && s.resource==surface.resource &&
        s.width==surface.width && s.height==surface.height && s.logical_w==surface.logical_w &&
        s.logical_h==surface.logical_h && s.scale==surface.scale && same(s.x_scale,surface.x_scale) &&
        s.color_format==surface.color_format;
    const bool materials=node.material.get()==material &&
        old.native_image==draw.native_image && old.replacement==draw.replacement && sampled &&
        (&node.program_state()==&program || node.program_state()==program);
    // The paint owns its scissor and room culling route, not a destination.
    // Recording binds the current color/depth and checks its depth domain.
    const bool native=node.scissor==scissor && old.room_visibility==draw.room_visibility &&
        old.room_member==draw.room_member && old.width==draw.width && old.height==draw.height;
    return (pose ? 0u : unsigned(Change::pose_inputs)) | (materials ? 0u : unsigned(Change::material_inputs)) |
        (native ? 0u : unsigned(Change::native_inputs));
}

void scene_world_draw(SceneWorldDraw &&draw) {
    using namespace live;
    const auto &object=draw.object;
    if (draw_trace::current) [[unlikely]] ++draw_trace::current->source_objects;
    if (!SC.on) throw std::runtime_error("Resident world renderer is not initialized");
    // draw_world_geometry validates the complete immutable source before
    // adapting its material. Admission must not rescan every matrix here.
    assert(scene_source::valid(object));
    const auto *setup=draw.setup.data();
    const SceneWork::WorldKey instance_key{object.lifetime,object.instance};
    auto *previous=LV.world_states.find(instance_key);
    const auto &material_setup=draw.setup; // Attachment identity is separate from the source program.
    const bool known_setup=previous && previous->second.material &&
        previous->second.material_setup==material_setup;
    const auto admission=known_setup ? previous->second.admission_look : classify(setup,decodable_of(setup));
    if (!admission.ok) throw std::runtime_error(std::string("World material: ")+admission.why);
    const auto skipped=[&](const char *why) {
        if (!draw_trace::current || !draw_trace::bucket_details()) return;
        const auto id=draw_trace::current->id();
        std::fprintf(stderr,
            "[world-object-admission] route=%s source=%llu next=%llu serial=%llu lifetime=%llu instance=%llu resource=%llu decision=%s\n",
            id.route,draw_trace::number(id.source),draw_trace::number(id.next),draw_trace::number(id.serial),
            draw_trace::number(object.lifetime),draw_trace::number(object.instance),draw_trace::number(object.resource),why);
    };
    if (admission.skip) {skipped("material_skip");return;}
    const auto access=scene_attachment_writes(setup);
    if (!access.any()) {skipped("no_attachment_write");return;}
    // Acquire the ordered source before binding or writing the target. A draw
    // sampling its own surface must keep the previous color generation.
    auto surface=scene_read_color(draw.texture_surface);
    if (draw.texture_surface && !surface) throw std::runtime_error("World source surface is unavailable");
    SceneBatch target{};
    target.width=draw.width;target.height=draw.height;
    target.color_format=setup[3];target.depth_format=setup[6];
    target.maxy=int(setup[11]>>16); target.frame=object.frame;
    target.color_resource=draw.color_resource;target.depth_resource=draw.depth_resource;
    scene_bind_target(target);
    const auto projection=scene_x_projection(SC.chart().x_scale);
    const std::array<std::uint32_t,4> chart{SC.chart().width,SC.chart().height,SC.chart().logical_w,SC.chart().logical_h};
    std::array<std::uint32_t,4> scissor{};
    if (known_setup && previous->second.scissor_chart==chart &&
        previous->second.material_projection==projection) {
        scissor=previous->second.scissor;
    } else scene_physical_scissor(setup,scissor.data());
    // An empty draw must not detach or invalidate the attachment it never writes.
    if (!scissor[2] || !scissor[3]) {skipped("empty_scissor");return;}
    // A depth-only motion recipe can become a new source endpoint.
    // Explicit native surface readers retain the color through their last use.
    const auto fork_reason=access.color ? SceneForkReason::world_color : SceneForkReason::world_motion_depth;
    if ((access.color || (surface && surface.color==SC.target().gen->color)) && !writable_scene(SC.target().gen.get(),fork_reason))
        throw std::runtime_error("World target lease allocation failed");
    SC.target().gen->requires_visual_scene=true;
    SC.target().gen->surface_layout.color=access.color; SC.target().gen->surface_layout.depth=access.depth;
    const auto *adjacent=LV.world_states.last;
    auto &parameters=LV.world_states.admit(instance_key,previous);
    const auto &alternate=object.geometry->repeat_surface;
    const auto &geometry=alternate && object.program && object.program->program==6 &&
        !object.program->skin && !object.program->uv && !surface && !draw.replacement &&
        object.space==scene_source::WorldSpace::world &&
        (setup[0]&(2u|16u))==2u && !(setup[7]&(15u<<24)) ? alternate : object.geometry;
    const auto mesh=LV.world_resources.get({object.lifetime,object.resource,geometry->variant},geometry,
        [&] { return resident_mesh(geometry); },
        [](const auto &prior,const auto &next){return prior.equivalent_ordered_vertices(next);},&parameters.mesh);
    LV.world_states.publish_resource(parameters,object.resource);
    const bool same_image=[&] {
        if(!parameters.material)return false;
        const auto &image=parameters.material->replacement;
        return draw.replacement ? image && image->source==draw.replacement &&
            image->exact_alpha==(draw.replacement.image->format==3 && replacement_requires_exact_alpha(setup)) : !image;
    }();
    const auto surface_projection=surface ? scene_x_projection(surface.x_scale) : 0u;
    const bool full_rgb_target=bool(SC.target().gen->surface_layout.color_format&kNativeFullRgb);
    const auto same_surface_chart=[&] {
        if (!parameters.material) return false;
        const auto &words=parameters.material->setup;
        return bool(words[raster_word::source_flags]&4096u)==bool(surface) &&
            (!surface || (words[raster_word::chart+2]==surface.logical_w && words[raster_word::chart+3]==surface.logical_h &&
                          words[raster_word::chart+4]==surface_projection && words[raster_word::chart+5]==surface.color_format));
    }();
    const bool qmap=(object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
        object.source.version==scene_source::qmap_version &&
        (object.source.kind==scene_source::qmap_rectangle || object.source.kind==scene_source::qmap_quad);
    // Mesh equivalence does not certify the author's projection route.
    // Model and floor programs disable authored atlas and opacity charts.
    const bool authored_chart=!object.program && !object.floor_plane_count &&
        object.uv_transform==std::array{1.f,1.f,0.f,0.f};
    // Material geometry reads topology, UV and position rows, never the
    // independently selected skin prefix. Preserve the canonical mesh proof
    // instead of rebuilding these operands for equivalent lazy snapshots.
    const bool same_material=known_setup && same_image && same_surface_chart &&
        parameters.material->setup[SceneRasterState::full_rgb_target]==unsigned(full_rgb_target) &&
        parameters.material->native_image==draw.native_image &&
        parameters.material_projection==projection && parameters.material_mip_policy==draw.mip_policy &&
        parameters.material_geometry==mesh->source && parameters.material_atlas_cell==object.atlas_cell &&
        parameters.material_qmap==qmap && parameters.material_authored_chart==authored_chart &&
        parameters.static_texture==draw.static_texture;
    if (!same_material) {
        auto look=admission;
        look.sloped_depth=true; // source integer Z is evaluated after GPU projection
        std::array<std::uint32_t,kHwSetup> words{};
        std::ranges::copy(material_setup,words.begin());
        words[SceneRasterState::full_rgb_target]=full_rgb_target;
        words[raster_word::sloped_depth]=1;
        const auto modes=setup[7];
        const auto a=(modes>>12)&3u,b=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        const bool source_rgb=!(setup[0]&8u) || (a<3u && b<3u && c<3u && d==0u &&
            (a==b || (c==2u && (setup[9]&255u)==0u)));
        const auto blend_source=mesh->byte_fog ? BlendSource::world_byte_fog : BlendSource::world;
        auto &attachment=words[raster_word::attachment];
        attachment=native_attachment_blend(setup,look,blend_source);
        if (g_native_color_state && !attachment && look.native_compose && setup[3]<=1 && !(setup[0]&128u)) {
            // Source-only color and whole-byte FBMSK can use the native
            // attachment mask independently of the depth path. CT24 never
            // writes physical alpha. CT32 RGB_ONLY conditionally preserves it.
            bool whole_bytes=true; unsigned channels=0;
            for (unsigned channel=0;channel<(setup[3] ? 3u : 4u);++channel) {
                const auto byte=(setup[4]>>(channel*8))&255u;
                whole_bytes &= byte==0 || byte==255;
                if (!byte) channels|=1u<<channel;
            }
            const unsigned alpha_test=(setup[0]&64u) ? modes&7u : 1u;
            const unsigned alpha_fail=(modes>>4)&3u;
            if (alpha_test==0u && alpha_fail==3u) channels&=7u;
            const bool conditional_alpha=alpha_test>1u && alpha_fail==3u && (channels&8u);
            if (!look.mask || (source_rgb && whole_bytes && !conditional_alpha)) {
                look.mask&=channels;
                attachment=1;
            }
        }
        // ZB_ONLY writes depth on both alpha outcomes. With RGB as the only
        // writable color, failed samples can contribute zero through the
        // attachment blender while still emitting their exact integer depth.
        const bool replace_rgb=(source_rgb && (!look.native_compose || attachment==1u)) ||
            (attachment==2u && !look.blend);
        const bool preserve_rgb=attachment>=2u && look.blend && look.dst==kOne && look.op!=1u;
        if (look.mask && !(look.mask&8u) && look.two_pass && ((modes>>4)&3u)==2u &&
            (replace_rgb || preserve_rgb)) {
            if (replace_rgb) {
                look.blend=true;look.src=kOne;look.dst=kInvSrcA;look.op=0;
                attachment=1;
            }
            look.two_pass=false;
            attachment|=8u; // shader emits a neutral RGB contribution on AFAIL
        }
        look.direct_color=look.native_compose && attachment!=0;
        words[raster_word::projection]=projection;
        words[raster_word::mip_policy]=draw.mip_policy;
        if(surface) {
            words[raster_word::source_flags]|=4096u;
            words[raster_word::chart+2]=surface.logical_w;words[raster_word::chart+3]=surface.logical_h;
            words[raster_word::chart+4]=surface_projection;words[raster_word::chart+5]=surface.color_format;
            words[raster_word::mip_policy]=0; // Rendered surfaces own level zero.
        } else if(object.atlas_cell && authored_chart) {
            // The authored cell constrains source texels before color
            // decoding. Direct-color and indexed images share its edges.
            native_sprite_sampling::apply_atlas_cell(words.data(),*object.atlas_cell);
        }
        if (!surface && object.geometry->topology==scene_source::WorldTopology::rectangle && (setup[0]&(2u|16u))==(2u|16u)) {
            const auto &a=object.geometry->vertex(0).uv,&b=object.geometry->vertex(1).uv;
            const native_sprite_sampling::Footprint footprint{
                {native_sprite_sampling::continuous_span(a[0],b[0]),native_sprite_sampling::continuous_span(a[1],b[1])},
                native_sprite_sampling::Chart::continuous_uv};
            footprint.apply(words.data());
        }
        if(draw.replacement) {
            std::ranges::copy(draw.replacement.descriptor,words.begin()+raster_word::replacement);
            look.scene_rgba8=true;
        }
        if(object.geometry->topology==scene_source::WorldTopology::triangles ||
           object.geometry->topology==scene_source::WorldTopology::strip ||
           object.geometry->topology==scene_source::WorldTopology::fan) {
            ScenePrimitive primitive;
            if(draw.static_texture)primitive.provenance=kSceneStaticTexture;
            const auto image=draw.replacement ? std::span<const std::uint32_t>(draw.replacement.descriptor) :
                std::span<const std::uint32_t>{};
            if(scene_material_af(words.data(),primitive,image))words[raster_word::source_flags]|=1048576u;
            if (draw.native_image && !surface && !draw.replacement && !words[raster_word::mip_policy] && (words[0]&2u))
                stock_triangle_address(words);
        }
        std::optional<std::array<unsigned,4>> atlas_taps;
        if (draw.native_image && draw.native_image->palette && !draw.replacement &&
            (qmap || object.atlas_cell) && object.geometry->count<=4 && authored_chart) {
            const auto &first=object.geometry->vertex(0).uv;
            std::array<float,4> uv{first[0],first[1],first[0],first[1]};
            for (unsigned i=0;i<object.geometry->count;++i) {
                const auto vertex=object.geometry->vertex(i);
                for (unsigned axis=0;axis<2;++axis) {
                    uv[axis]=std::min(uv[axis],vertex.uv[axis]);
                    uv[axis+2]=std::max(uv[axis+2],vertex.uv[axis]);
                }
            }
            std::array<unsigned,4> taps{};
            if (native_sprite_sampling::atlas_opacity_taps(words.data(),uv,taps)) atlas_taps=taps;
        }
        const auto raster=pc_material::decode(words.data());
        // F_FIELD_CUTOUT uses a native flag above the 16 authored bits.
        // Only linear indexed field art with ordinary source-over may
        // discard hidden RGB. Never change additive effects or depth gates.
        if((qmap || object.atlas_cell) && authored_chart && draw.native_image && !surface &&
           !draw.replacement && !draw.mip_policy && scene_indexed_psm(words[14]) &&
           (words[0]&(16384u|1024u))==16384u && qmap_alpha_support::zero_opacity_is_inert(raster))
            words[0]|=65536u;
        std::optional<qmap_alpha_support::Chart> qmap_chart;
        const auto &mesh_shape=*object.geometry;
        const bool billboard_chart=(mesh_shape.topology==scene_source::WorldTopology::rectangle && mesh_shape.count==2) ||
            (mesh_shape.topology==scene_source::WorldTopology::strip && mesh_shape.count==4);
        if(qmap && billboard_chart && draw.native_image &&
           draw.native_image->levels==1 && draw.native_image->palette && !draw.replacement &&
           authored_chart &&
           qmap_alpha_support::zero_opacity_is_inert(raster)) {
            qmap_chart=qmap_alpha_support::authored_chart(words.data(),qmap_alpha_support::source_uv(*object.geometry));
        }
        // The UV chart belongs to the decoded image revision. The mapped XY
        // footprint uses the canonical ordered geometry selected above.
        const auto qmap_geometry=qmap_chart ? mesh->source : nullptr;
        if (!parameters.material || parameters.material->setup!=words || !same_image ||
            parameters.material->native_image!=draw.native_image || parameters.material->atlas_taps!=atlas_taps ||
            parameters.material->qmap_geometry!=qmap_geometry) {
            // A plain HiP material has no geometry-dependent alpha chart or
            // mutable surface. Adjacent rows can retain one exact owner instead
            // of keeping separate decoded setup, image and pipeline templates.
            // Per-draw alpha/depth proof still selects the physical/visual plan.
            const auto *adjacent_material=adjacent!=&parameters && adjacent ? adjacent->material.get() : nullptr;
            if (adjacent_material && object.program && !authored_chart && !qmap && !surface && draw.native_image &&
                !draw.replacement && !object.atlas_cell && !atlas_taps && !qmap_chart &&
                !adjacent_material->replacement && !adjacent_material->atlas_taps && !adjacent_material->qmap_chart && !adjacent_material->qmap_geometry &&
                adjacent_material->native_image==draw.native_image && adjacent_material->setup==words && adjacent_material->look==look &&
                adjacent_material->look.fused_afail==look.fused_afail && adjacent_material->look.hardware_z==look.hardware_z &&
                adjacent_material->look.live_exact_depth==look.live_exact_depth && adjacent_material->look.reads_fork_alpha==look.reads_fork_alpha) {
                parameters.material=adjacent->material;
            } else {
                auto material=std::make_shared<WorldMaterial>();
                material->setup=words; material->look=look;
                material->authored=raster;
                material->atlas_taps=atlas_taps;
                material->qmap_chart=qmap_chart;
                material->qmap_geometry=qmap_geometry;
                if (!material->authored.pose_dependent())
                    material->visual_plans.variants[0].material=pc_material::compile(material->authored);
                material->native_image=draw.native_image;
                material->replacement=same_image ? parameters.material->replacement : resident_world_image(draw);
                parameters.material=std::move(material);
            }
        }
        parameters.admission_look=admission;
        parameters.material_setup=material_setup;
        parameters.material_mip_policy=draw.mip_policy;
        parameters.material_geometry=mesh->source;
        parameters.material_qmap=qmap;parameters.material_authored_chart=authored_chart;
        parameters.material_atlas_cell=object.atlas_cell;
        parameters.material_projection=projection;
        parameters.static_texture=draw.static_texture;
    }
    const auto id=object.program ? object.program->program : 0u;
    const bool rigid=object.animation && (id==6 || id==7 || id==9 || id==10) &&
        !object.program->skin && !object.program->uv && !surface && !draw.room_visibility &&
        object.space==scene_source::WorldSpace::world && !object.floor_plane_count &&
        object.panorama_edge==scene_source::PanoramaEdge::none;
    const auto acquire=[&] {
        if(rigid) {
            // These draws already publish a new animated pose lease. Keep
            // mesh, material and program residency, not a second per-object
            // owner to recycle the independently retained publication.
            parameters.instances.reset();
            return std::pair{std::make_shared<WorldInstance>(),false};
        }
        if(!parameters.instances)parameters.instances=std::make_shared<SceneWork::WorldInstancePool>();
        return parameters.instances->acquire(object.resource);
    };
    auto [instance,pooled]=acquire();
    decltype(instance->skin_prefix) skin_prefix=object.program && object.program->program==5 ?
        mesh->skin_at(*object.geometry) : nullptr;
    // The previous source is still the instance's draw here.
    const auto program=source_world_program(object,parameters.program);
    const auto &program_state=program->state;
    // A returned instance may never have reached a sampler (most distant
    // HiP parts or a superseded scene). There is no proof to invalidate.
    if(pooled && (instance->preparations.visual.has_readers() ||
                  (instance->preparations.physical && instance->preparations.physical->has_readers()))) {
        const auto changes=world_publication_changes(*instance,draw,mesh,skin_prefix,parameters.material.get(),
            surface,program_state,scissor);
        // The reference pose binds to its first sampled viewport. A kept
        // pose bound to another chart rebinds at this publication's target.
        const auto &chart_gen=*SC.target().gen;
        const std::array rect{float(chart_gen.logical_w),float(chart_gen.logical_h),float(chart_gen.h),chart_gen.x_scale};
        const auto republish=[&](WorldDrawPreparation &preparation) {
            // CPU pose equality no longer includes allocation addresses.
            // A replacement geometry/prefix needs its own late-bound slice.
            if(instance->mesh!=mesh || instance->skin_prefix!=skin_prefix)preparation.uniform={};
            const bool bound=preparation.pending_source_pose ||
                (preparation.state.rect==rect && preparation.state.parameters[1]==float(chart_gen.w));
            preparation.republish(changes|(bound ? 0u : unsigned(WorldDrawPreparation::pose_inputs)));
        };
        republish(instance->preparations.visual);
        if(instance->preparations.physical)republish(*instance->preparations.physical);
    }
    instance->mesh=mesh; instance->material=parameters.material;
    instance->skin_prefix=std::move(skin_prefix);
    instance->sampled_surface=std::move(surface);
#ifdef _WIN32
    // The resolved player pose carries the render owner's immutable source token
    // through delayed encoding. Reset it on reuse of pooled instances.
    const auto actor_class=object.resource>>32;
    const auto source=(actor_class==0x41435452 || actor_class==0x41435453) &&
        std::uint32_t(object.resource)==0xd0ad50 ? ps2::renderer::input_source_frame() : 0;
    instance->player_qa_source=source && at1_input_response::includes(source) ? source : 0;
#endif
    // Decoding belongs to this draw's immutable image lease. A
    // reused untextured/replacement pose must not retain its previous texels.
    instance->texture.reset();
    if(object.program)parameters.program=program;
    instance->program=program;
    parameters.scissor_chart=chart;
    parameters.scissor=scissor;
    instance->scissor=scissor;
    auto &target_gen=*SC.target().gen;
    append_world(target_gen,authored_scene::layout.load(std::memory_order_acquire),instance);
    publish_depth_write(access.depth);
    if (access.color) pointer_color_write(target_gen,object.frame);
    if (access.color && (object.resource&0xff00000000000000ull)==scene_source::field_qmap_resource &&
        object.source.version==scene_source::qmap_version)
        target_gen.encounter_field=object.source.camera.generation;
    instance->source=std::move(draw);
    SC.target().triangles+=mesh->count/3;
}
} // namespace ps2::renderer::gpu::hw
