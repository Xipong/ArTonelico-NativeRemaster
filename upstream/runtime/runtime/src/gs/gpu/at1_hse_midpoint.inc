// Include in the render TU after gpu.cpp in the isolated candidate.
// No guest/EE calls; the caller supplies owner-issued, value-type pose witnesses.
namespace ps2::gs::gpu {
namespace {
namespace hse_midpoint {
using Words=std::vector<std::uint32_t>;
struct Projection {
    unsigned x{},y{},width{},height{}; // source XYOFFSET and zero-origin scissor
    bool operator==(const Projection &) const=default;
};
struct Continuity {
    // Allocation/scene generations from the owner, NOT addresses or TEX0.
    std::uint64_t frame{},actor{},resource{},camera{};
    unsigned part{};
};
struct Pose {
    std::uint64_t serial{};
    hse::Slot slot{};
    const BenchSubmit *sub{};
    Continuity ownership{};
    Projection projection{};
};

template<class Block>
bool exact(const Block &b,const Words &w,std::size_t at) {
    return at<=w.size() && b.size()<=w.size()-at && std::equal(b.begin(),b.end(),w.begin()+at);
}

// Regenerate all derived triangle fields from vertices, not by lerping words
// such as the inverse determinant, top-left mask, or the bounding box.
using Shape=std::array<std::uint32_t,kPrimWords>;
std::int64_t area(const hse::Kick &k) {
    const auto &a=k.vertices[0], &b=k.vertices[1], &c=k.vertices[2];
    const auto dx=[&](const auto &p){return std::int64_t(p[0])-a[0];};
    const auto dy=[&](const auto &p){return std::int64_t(p[1])-a[1];};
    return dx(b)*dy(c)-dx(c)*dy(b);
}
bool triangle(const hse::Kick &k,const Projection &projection,Shape &out) {
    Vertex v[3]{};
    for(unsigned i=0;i<3;++i) {
        const auto &p=k.vertices[i];
        if(p[0]<projection.x || p[0]>=projection.x+16*projection.width ||
           p[1]<projection.y || p[1]>=projection.y+16*projection.height || p[2]>0xffffff) return false;
        v[i].x=p[0];v[i].y=p[1];v[i].z=p[2];v[i].u=p[3];v[i].v=p[4];
        v[i].r=p[5]&255;v[i].g=(p[5]>>8)&255;v[i].b=(p[5]>>16)&255;v[i].a=p[5]>>24;
        v[i].q=std::bit_cast<float>(p[6]);v[i].s=std::bit_cast<float>(p[7]);v[i].t=std::bit_cast<float>(p[8]);v[i].f=p[9];
    }
    std::uint32_t rec[kPrimWords]{};
    int box[4];
    if(!prim_setup::triangle(rec,box,v,projection.x,projection.y,1.f,(projection.width-1)<<16,(projection.height-1)<<16,
                             true,false))return false; // PRE/PRIM=0x154, FST, flat
    rec[2]=unsigned(box[0])|(unsigned(box[1])<<16);
    rec[3]=unsigned(box[2])|(unsigned(box[3])<<16);
    std::copy(std::begin(rec),std::end(rec),out.begin());
    return true;
}

const std::uint32_t *params(const BenchSubmit &sub) {
    if(sub.commands.size()!=2 || sub.commands[0].pipeline!=kLoadClut || sub.commands[1].pipeline!=kRaster ||
       sub.commands[0].param!=0 || sub.commands[1].param!=1 || sub.commands[0].mip || sub.commands[1].mip ||
       sub.params.size()!=2*kParamStride/4 || !sub.cache_writes.empty())return nullptr;
    const auto *p=sub.params.data()+kParamStride/4;
    const auto &cmd=sub.commands.back();
    if(p[0]>p[1] || p[1]>sub.arena.size() || p[2]>p[0] || p[0]-p[2]!=kSetupWords+1 || // arena_append adds one guard word
       p[1]-p[0]<2 || !p[3] || p[3]>(p[1]-p[0]-2)/2 || p[4]!=p[0]+2*p[3]+2 ||
       p[5] || p[6] || p[9]!=~0u || p[10]!=~0u ||
       cmd.x!=std::min(p[3],1024u) || cmd.y!=(p[3]+1023)/1024)return nullptr;
    return p;
}

enum class Reject { ok, ownership, topology, state };
Reject qualify(const Pose &c) {
    if(!c.sub || !c.ownership.frame || !c.ownership.actor || !c.ownership.resource || !c.ownership.camera ||
       !c.serial || c.serial!=c.sub->scene_submission || !hse::valid(c.slot.sealed) ||
       !hse::current(c.slot.sealed) || !c.slot.result.complete)return Reject::ownership;
    const auto &v=c.projection;
    if(v.x>65535||v.y>65535||!v.width||!v.height||v.width>2048||v.height>2048)return Reject::topology;
    const auto &[first,second]=c.slot.result.kicks;
    if(c.slot.result.count!=2 || first.xyz2_ordinal!=3 || second.xyz2_ordinal!=4 ||
       first.tex0!=second.tex0 || first.vertices[1]!=second.vertices[0] || first.vertices[2]!=second.vertices[1])
        return Reject::topology;
    const auto *p=params(*c.sub);
    if(!p || c.sub->arena.size()-p[1]!=2*kPrimWords)return Reject::state;
    const auto *setup=c.sub->arena.data()+p[2];
    if(setup[10]!=(v.width-1)<<16 || setup[11]!=(v.height-1)<<16)return Reject::state;
    for(unsigned i=0;i<2;++i) {
        const auto &r=c.slot.raster[i];
        if(r.stage!=hse::RasterStage::completed || r.submission!=c.serial || r.command!=1 || r.param!=1 ||
           r.batch_count!=2 || r.batch_first!=p[1] || r.word!=p[1]+i*kPrimWords ||
           r.x!=c.sub->commands[1].x || r.y!=c.sub->commands[1].y || !exact(r.shape,c.sub->arena,r.word) ||
           !exact(r.setup,c.sub->arena,p[2]) || !exact(r.params,c.sub->params,kParamStride/4))return Reject::ownership;
        Shape check{};
        if(!triangle(c.slot.result.kicks[i],c.projection,check) || check!=r.shape)
            return Reject::topology; // also refuses special shape flags and setup indices
    }
    return Reject::ok;
}

Reject sample(const Pose &a,const Pose &b,BenchSubmit &out) {
    if(const auto why=qualify(a);why!=Reject::ok)return why;
    if(const auto why=qualify(b);why!=Reject::ok)return why;
    if(a.ownership.frame>=b.ownership.frame || b.ownership.frame-a.ownership.frame!=1 ||
       a.ownership.actor!=b.ownership.actor || a.ownership.resource!=b.ownership.resource ||
       a.ownership.camera!=b.ownership.camera || a.ownership.part!=b.ownership.part ||
       a.projection!=b.projection || a.slot.result.kicks[0].tex0!=b.slot.result.kicks[0].tex0 ||
       a.serial>=b.serial || a.slot.sealed.dma_sequence>=b.slot.sealed.dma_sequence)return Reject::ownership;
    const auto *p=params(*a.sub),*q=params(*b.sub);
    const auto &ca=a.sub->commands.front(),&cb=b.sub->commands.front();
    if(ca.x!=cb.x || ca.y!=cb.y || !std::equal(a.sub->params.begin(),a.sub->params.begin()+kParamStride/4,b.sub->params.begin()) ||
       p[0]!=q[0] || !std::equal(a.sub->arena.begin(),a.sub->arena.begin()+p[0],b.sub->arena.begin()))return Reject::state;
    for(unsigned i=0;i<kParamStride/4;++i)if(i!=1&&i!=3&&i!=4&&p[i]!=q[i])return Reject::state;

    std::array<std::uint32_t,2*kPrimWords> records{};
    for(unsigned i=0;i<2;++i) {
        const auto &u=a.slot.result.kicks[i],&v=b.slot.result.kicks[i];
        auto mid=u;
        for(unsigned j=0;j<3;++j)for(unsigned field=0;field<10;++field) {
            const auto x=u.vertices[j][field],y=v.vertices[j][field];
            if(field>=3) { if(x!=y)return Reject::state; }
            else {
                // Only a small correspondence on the original integer grids.
                if(std::max(x,y)-std::min(x,y)>256)return Reject::topology;
                mid.vertices[j][field]=(x+y)/2;
            }
        }
        const auto sign=[](auto n){return (n>0)-(n<0);};
        if(!area(mid) || sign(area(u))!=sign(area(mid)) || sign(area(v))!=sign(area(mid)))return Reject::topology;
        Shape record{};
        if(!triangle(mid,a.projection,record))return Reject::topology;
        std::copy(record.begin(),record.end(),records.begin()+i*kPrimWords);
    }
    auto candidate=*a.sub;
    auto &arena=candidate.arena;
    arena.resize(p[0]);
    const auto lists=tiles::build_now(records.data(),2,[](void *ctx,std::size_t n){
        auto &words=*static_cast<Words *>(ctx);
        const auto offset=words.size();words.resize(offset+n);return words.data()+offset;
    },&arena);
    if(!lists.tiles || lists.words!=arena.size()-p[0])return Reject::topology;
    auto *r=candidate.params.data()+kParamStride/4;
    r[1]=arena.size();r[3]=lists.tiles;r[4]=p[0]+2*lists.tiles+2;
    arena.insert(arena.end(),records.begin(),records.end());
    auto &cmd=candidate.commands.back();cmd.x=std::min(lists.tiles,1024u);cmd.y=(lists.tiles+1023)/1024;
    out=std::move(candidate);
    return Reject::ok;
}

// Complete-scene whitelist: opaque full-field CT32 upload, exactly the two
// owned kicks, optional opaque static occluder upload, then one scanout. A
// carried framebuffer, extra draw, feedback, or unknown transfer never arms.
struct Rectangle { unsigned x{},y{},width{},height{}; };
struct Field {unsigned bp{},bw{},width{},height{},base{};};

bool one_command(const BenchSubmit &sub,Pipeline pipeline) {
    return sub.commands.size()==1 && sub.commands[0].pipeline==pipeline &&
        !sub.commands[0].param && !sub.commands[0].mip &&
        sub.params.size()==kParamStride/4 && sub.cache_writes.empty();
}

bool display_field(const BenchSubmit &sub,std::uint64_t token,unsigned base,Field &out) {
    if(sub.scanout_frame!=token || !one_command(sub,kDisplay) || !sub.arena.empty())return false;
    const auto *p=sub.params.data();
    const auto &c=sub.commands.front();
    const auto samples=std::uint64_t(p[5])*p[6];
    if(p[0]>=kMemorySize/256 || p[0]%32 || !p[1] || p[1]>32 || p[2]!=PSMCT32 || p[3] || p[4] ||
       !p[5] || p[5]!=64*p[1] || !p[6] || p[6]>2048 || p[7] || p[8]!=base ||
       (base!=field_base(0)&&base!=field_base(1)) || p[9] || samples>g_field_words ||
       c.x!=(p[5]+7)/8 || c.y!=(p[6]+7)/8)return false;
    const auto range=region(p[0],p[1],PSMCT32,0,0,p[5]-1,p[6]-1);
    if(range.hi>kMemorySize)return false; // no wrap/alias within the displayed target
    out={p[0],p[1],p[5],p[6],p[8]};
    return true;
}

bool upload(const BenchSubmit &sub,const Field &field,bool complete,Rectangle &rect) {
    if(sub.scanout_frame || !one_command(sub,kUpload))return false;
    const auto *p=sub.params.data();
    const auto at=p[0];
    if(p[1]!=1 || at>sub.arena.size() || sub.arena.size()-at!=12)return false;
    const auto *r=sub.arena.data()+at;
    if(r[0]!=field.bp || r[1]!=field.bw || r[2]!=PSMCT32 || r[3]>=field.width || r[4]>=field.height ||
       !r[5] || r[5]>field.width-r[3] || r[6] || !r[7] || r[7]%r[5] || r[7]/r[5]>field.height-r[4] ||
       r[8] || r[9] || r[10]!=32 || r[11] || p[2]!=r[7] || std::uint64_t(r[7])+1!=at)return false;
    const auto groups=(r[7]+63)/64;
    const auto &c=sub.commands.front();
    if(c.x!=std::min(groups,1024u) || c.y!=(groups+1023)/1024)return false;
    rect={r[3],r[4],r[5],r[7]/r[5]};
    return !complete || (!rect.x && !rect.y && rect.width==field.width && rect.height==field.height);
}

bool same_upload(const BenchSubmit &a,const BenchSubmit &b,const Field &f,bool complete) {
    Rectangle rect,other;
    return upload(a,f,complete,rect) && upload(b,f,complete,other) && a.params==b.params && a.arena==b.arena;
}

bool isolated_target(const Pose &pose,const Field &field) {
    const auto &setup=pose.slot.raster[0].setup;
    const auto tex0=pose.slot.result.kicks[0].tex0;
    // Only the witnessed non-mip, PSMT8 256x256/CSM1 CT16 CLUT lane. Reject
    // depth reads/writes and non-repeat clamps rather than infer extra coverage.
    if(setup[1]!=field.bp || setup[2]!=field.bw || setup[3]!=PSMCT32 ||
       !(setup[0]&32u) || (setup[0]&512u) || (setup[7]&0x0f000000u) ||
       pose.projection.width>field.width || pose.projection.height>field.height ||
       setup[14]!=PSMT8 || setup[15]!=0x808 || setup[13]!=4 ||
       ((tex0>>51)&0x1f)!=PSMCT16)return false;
    const auto dest=region(field.bp,field.bw,PSMCT32,0,0,field.width-1,field.height-1);
    const auto tex=region(setup[12],setup[13],PSMT8,0,0,255,255);
    const auto clut=((tex0>>37)&0x3fffu)*256;
    return tex.hi<=kMemorySize && clut+8192<=kMemorySize &&
        !dest.overlaps(tex.lo,tex.hi) && !dest.overlaps(clut,clut+8192);
}

enum class PresentResult { armed, source, scene, geometry, resources, parity };
using Current = bool (*)(const Pose &,const Pose &); // continuity owner revalidates its leases

// Call after sealing both render boundaries and before the pending original's
// deadline. Success consumes the isolated writer; no code can overwrite the
// private field from which the old repeat fence will blit. On decline the
// original stays pending. No simulation or presents are issued here.
PresentResult prepare(std::span<const BenchSubmit> left,std::span<const BenchSubmit> right,
                     const Pose &a,const Pose &b,Current current) {
    if(!current || !a.ownership.frame || a.ownership.frame>=~std::uint64_t{}-1)return PresentResult::source;
    const auto token=a.ownership.frame+1;
    const auto floor=at1_scene_provenance::minimum_serial.load();
    const auto valid_source=[&] {
        return midpoint_source_current(token,floor) && hse::current(a.slot.sealed) &&
            hse::current(b.slot.sealed) && current(a,b);
    };
    if(!valid_source() || g_owned_midpoint.group)return PresentResult::source;
    if(left.size()!=right.size() || (left.size()!=3 && left.size()!=4) ||
       a.sub!=&left[1] || b.sub!=&right[1] || a.sub->scanout_frame || b.sub->scanout_frame)return PresentResult::scene;
    Field first,last;
    if(g_picture.blit[4] || g_picture.blit[2]==g_picture.blit[3] ||
       !display_field(left.back(),token,g_picture.blit[3],first) ||
       !display_field(right.back(),token+1,g_picture.blit[2],last) ||
       first.width!=last.width || first.height!=last.height || first.bp!=last.bp || first.bw!=last.bw ||
       first.width!=g_picture.blit[0] || first.height!=g_picture.blit[1] ||
       !same_upload(left[0],right[0],first,true) ||
       (left.size()==4 && !same_upload(left[2],right[2],first,false)))return PresentResult::scene;

    const std::array<WGPUBuffer,8> live{g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded};
    if(g_scale!=1 || g_tile!=16 || g_pc_scene || g_mode!=Mode::primary || g_hd.enabled() || g_profile_out ||
       !g_replay || !g_replay->ready() || g_replay_refusal || live!=g_replay_sources ||
       g_device!=g_replay_device || g_scale!=g_replay_scale)return PresentResult::resources;
    try {
        BenchSubmit sampled;
        if(sample(a,b,sampled)!=Reject::ok || !isolated_target(a,first))return PresentResult::geometry;
        if(!wait_gpu() || !valid_source())return PresentResult::source;
        // Check the entire earlier/later streams against actual originals and
        // every persistent binding. Relative sequencing and both fields matter;
        // exact endpoint parity is not inferred merely from matching BG pixels.
        const auto lookup=[](const Command &c){return pipeline_of(c);};
        const auto prefix=std::span<const BenchSubmit>(g_bench.subs);
        if(prefix.size()!=left.size()+right.size() || prefix.data()!=left.data() ||
           prefix.data()+left.size()!=right.data())return PresentResult::scene;
        if(!g_replay->run(prefix,lookup) || !wait_gpu() || !valid_source())return PresentResult::resources;
        std::array<Words,8> originals;
        for(unsigned i:{0u,1u,4u,5u,6u,7u}) {
            if(!live[i] || wgpuBufferGetSize(live[i])!=g_replay->bytes(i))return PresentResult::resources;
            auto &src=originals[i];
            src.resize(g_replay->bytes(i)/4);
            Words replay(src.size());
            if(!read_replay_buffer(live[i],src.size()*4,src.data()) ||
               !read_replay_buffer(g_replay->working(i),replay.size()*4,replay.data()))return PresentResult::resources;
            if(src!=replay) {
                const auto bad=std::mismatch(src.begin(),src.end(),replay.begin());
                std::fprintf(stderr,"[gpu-hse-motion] baseline parity refused: binding=%u word=%zu\n",
                    i,std::size_t(bad.first-src.begin()));
                return PresentResult::parity;
            }
        }
        const auto count=std::size_t(first.width)*first.height;
        const auto &scratch=originals[kReplayScratchBinding];
        if(first.base>scratch.size() || count>scratch.size()-first.base ||
           last.base>scratch.size() || count>scratch.size()-last.base)return PresentResult::resources;
        const auto older=std::span(scratch).subspan(first.base,count);
        const auto newer=std::span(scratch).subspan(last.base,count);
        if(std::ranges::equal(older,newer))return PresentResult::parity;
        // The midpoint replays the full earlier frame with the owned batch
        // replaced, not over an endpoint. Both the base and occluder re-run.
        auto scene=std::vector<BenchSubmit>(left.begin(),left.end());
        scene[1]=std::move(sampled);
        if(!g_replay->run(scene,lookup) || !wait_gpu() || !valid_source())return PresentResult::resources;
        Words middle(count);
        const auto offset=std::uint64_t(first.base)*4, bytes=std::uint64_t(count)*4;
        if(!read_back(g_replay->working(kReplayScratchBinding),bytes,middle.data(),offset))return PresentResult::resources;
        if(std::ranges::equal(older,middle) || std::ranges::equal(newer,middle)) {
            std::fprintf(stderr,"[gpu-hse-motion] refused identical midpoint\n");
            return PresentResult::parity;
        }
        for(unsigned i:{0u,1u,4u,5u,6u,7u}) {
            Words unchanged(originals[i].size());
            if(!read_replay_buffer(live[i],unchanged.size()*4,unchanged.data()) || unchanged!=originals[i])
                return PresentResult::parity;
        }
        if(!valid_source())return PresentResult::source;
        arm_midpoint_repeat(MidpointScanout{token,floor,offset,bytes,first.width,first.height,{},{},true});
        if(!g_owned_midpoint.group)return PresentResult::resources;
        g_replay.reset();
        return PresentResult::armed;
    } catch(const std::bad_alloc &) {
        return PresentResult::resources;
    }
}

} // namespace hse_midpoint
} // namespace
} // namespace ps2::gs::gpu
