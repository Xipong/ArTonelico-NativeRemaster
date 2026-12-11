// Compare the production Screen sprite recorder with independent snapshot,
// local attachment, and storage Interlock routes on identical inputs.
namespace pc_material_test {
void ct24_sprite_interlock_pixels() {
    using namespace live;
    namespace visual=::at1::vulkan_scene;
    constexpr unsigned w=64,h=40,rgba=0xa7534b31u,raw_z=0xfedcba98u;
    constexpr float float_z=.375021f;
    auto texture=make_sampled_texture(g_device,At1VkTextureFormat_RGBA8Unorm,4,4,1);
    constexpr std::array<unsigned,16> texels{
        0x00ff3a27u,0x017affc1u,0x3fc07011u,0x4077fc02u,
        0x7f801127u,0x80e2cf16u,0x81d538f0u,0xcf062ac0u,
        0xff52bb90u,0x002f0aeeu,0x40b8d5f1u,0x80fe1700u,
        0xcf3fa7b4u,0x7f20e5a2u,0x0182e71bu,0xff85a203u};
    const At1VkRgba8MipData mip{texels.data(),texels.size()};
    need(at1VkUploadRgba8MipChain(g_device,texture->texture,1,&mip),"upload mixed-alpha CT24 sprite image");
    texture->alpha={0,255,false};
    const auto make_scene=[&](bool linear,int shift=0) {
        auto scene=std::make_shared<OwnedScene>();
        scene->device=g_device;scene->continuity=1;scene->projection=1.f;scene->layout_generation=1;
        scene->width=scene->logical_w=w;scene->height=scene->logical_h=h;
        scene->clear={49,75,83,167};
        const auto layer=[&](unsigned mode,unsigned wrap,float x,float y,float width,float height,unsigned alpha) {
            OwnedScene::Draw draw{};draw.texture=texture;draw.destination=mode==0;
            auto &run=draw.run;
            run.look.native_compose=run.look.ct24_sprite=true;
            run.look.mask=7;run.look.blend=mode==0 || mode==3;
            if(mode==3)run.look.dst=kOne;
            run.shapes=1;run.vertices=6;
            run.scissor[0]=1;run.scissor[1]=2;run.scissor[2]=w-2;run.scissor[3]=h-3;
            OwnedScene::RasterSetup setup{};
            setup[0]=2u|8u|16u|32u|512u|2048u|8192u|(linear ? 16384u : 0u);
            setup[3]=PSMCT24;setup[7]=0x44100u|((wrap|(wrap<<2))<<24);
            setup[15]=2u|(2u<<8);setup[18]=1u|(2u<<16);setup[19]=3u<<16;
            setup[41]=4;setup[42]=setup[43]=3u<<16;setup[51]=mode;
            const auto vertex=[&](float xx,float yy) {
                return Vtx{xx,yy,0,193,111,237,float(alpha),
                    -19.f+(xx-x)/width*117.f,91.f-(yy-y)/height*125.f,1,0,0};
            };
            const std::array vertices{vertex(x,y),vertex(x+width,y),vertex(x,y+height),
                vertex(x+width,y),vertex(x+width,y+height),vertex(x,y+height)};
            scene->hold_draw(draw,setup.data(),vertices);
        };
        layer(0,0,2.25f,3.75f,40,29,207);
        layer(2,1,19.5f,4.25f,19,21,128);
        layer(5,2,8.75f,9.5f,30,17,173);
        layer(3,3,28.25f,6.75f,24,29,207);
        layer(0,1,12.25f+shift,12.75f,15,12,65);
        return scene;
    };
    const auto planned=[](const auto &geometry)->std::optional<std::size_t> {
        if constexpr(requires { geometry.ordered_sprite_spans; })return geometry.ordered_sprite_spans.size();
        else return {};
    };
    auto probe=make_scene(false);
    probe->prepare_source();
    if(const auto spans=planned(*probe->geometry)) {
        need(*spans!=0,"color-only CT24 destination readers have an ordered storage plan");
        for(unsigned refusal=0;refusal<6;++refusal) {
            auto adverse=make_scene(false);
            adverse->actions.resize(1);
            auto &draw=std::get<OwnedScene::Draw>(adverse->actions.front());
            if(refusal==0)draw.run.look.zwrite=true;
            if(refusal==1)draw.run.look.ztest=1;
            if(refusal==2)draw.run.look.two_pass=true;
            if(refusal==3)draw.run.look.sloped_depth=true;
            if(refusal==4)draw.self_source=true;
            if(refusal==5)draw.run.look.ct24_depth_sprite=true;
            adverse->actions_changed();adverse->prepare_source();
            need(planned(*adverse->geometry)==0,"depth or self-source sprite cannot enter a color-only storage span");
        }
        std::puts("PASS CT24 sprite storage planner: admit color-only readers and reject depth/self-source effects.");
    } else std::puts("SKIP CT24 sprite storage planner: unavailable in this production revision.");
    struct Routes {
        At1VkPipelineLayout local;
        At1VkRenderPipeline *storage;
        At1VkRenderPipeline saved;
        ~Routes(){g_gpu.local_color_pl=local;if(storage)*storage=saved;}
    } routes{g_gpu.local_color_pl,sprite_interlock_pipeline(g_gpu),nullptr};
    routes.saved=routes.storage ? *routes.storage : nullptr;
    auto bank=make_gen(w,h,w,h);bank->x_scale=1.f;
    const auto target=visual::VisualTarget::retain({1,w,h},bank->id,bank->color,bank->depth,0xffffffu);
    const auto initialize_planes=[&](At1VkEncoder encoder) {
        std::array<At1VkRenderPassColorAttachment,2> colors{
            AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        colors[0].view=bank->color;
        colors[0].clearValue={double(rgba&255u)/255.,double((rgba>>8)&255u)/255.,
            double((rgba>>16)&255u)/255.,double(rgba>>24)/255.};
        colors[1].view=bank->depth_owner->integer;colors[1].clearValue.r=double(raw_z);
        for(auto &color:colors){color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;}
        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=bank->depth;z.depthLoadOp=At1VkLoadOp_Clear;z.depthStoreOp=At1VkStoreOp_Store;z.depthClearValue=float_z;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=colors.size();desc.colorAttachments=colors.data();desc.depthStencilAttachment=&z;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
        need(pass,"clear independent CT24 color, raw Z and fractional D32");at1VkRenderPassEnd(pass);
        bank->depth_owner->authority=DepthAuthority::paired;
        bank->depth_owner->exact_float_view=bank->depth_owner->z16_range=bank->depth_owner->z24_range=false;
        bank->depth_owner->reset_dirty_integer();
    };
    const auto render=[&](const std::shared_ptr<OwnedScene> &scene,const char *route,bool physical,
                          const OwnedScene *prior=nullptr) {
        const auto encoder=at1VkBeginEncoding(g_device);
        if(physical)initialize_planes(encoder);
        BattleGpuWork work;
        auto *old=std::exchange(battle_gpu_work,&work);
        const auto before=sprite_interlock_draws;
        const auto before_passes=sprite_storage_passes,before_attachments=sprite_storage_attachment_passes;
        observed_sprite_storage_target=bank->color;
        const bool ok=physical ? scene->record(1,encoder,*target,bank.get(),0) :
            prior ? scene->record_over(*prior,1,encoder,*target) : scene->record_at(1,encoder,*target);
        battle_gpu_work=old;
        observed_sprite_storage_target=nullptr;
        need(ok,"record CT24 sprite stack through the production Screen recorder");
        const auto storage_draws=sprite_interlock_draws-before;
        if(std::string_view(route)=="interlock") {
            need(storage_draws>0,"storage comparison must execute the CT24 Interlock pipeline");
            need(sprite_storage_passes>before_passes && sprite_storage_attachment_passes==before_attachments,
                "CT24 storage draws use an attachmentless color-only pass");
            need(work.image_copies==0,"CT24 storage span needs no destination or depth snapshot");
            need(work.dispatches==0,"CT24 color-only storage never reconciles raw and raster depth");
        } else need(storage_draws==0,"control route must not execute a storage sprite draw");
        if(std::string_view(route)=="local")need(work.image_copies==0,"local CT24 stack has no destination snapshot");
        if(std::string_view(route)=="portable")need(work.image_copies>0,"portable oracle actually captures destination color");
        if(!physical)visual_target_planes(*target)->depth_owner->ensure_integer(encoder,w,h,target->depth());
        const auto exact=physical ? bank->depth_owner->integer : visual_target_planes(*target)->depth_owner->integer;
        const auto result=read(encoder,bank->color,bank->depth,w,h,exact);
        scene->recording_submitted(*target);
        if(physical) {
            need(std::ranges::all_of(result.color,[](unsigned value){return (value>>24)==(rgba>>24);}),
                "every CT24 route preserves the incoming destination alpha");
            need(std::ranges::all_of(result.exact,[](unsigned value){return value==raw_z;}) &&
                std::ranges::all_of(result.depth,[](float value){return value==float_z;}),
                "color-only sprites preserve independently authored raw Z and fractional D32 bit for bit");
        }
        std::printf("CT24_SPRITE_WORK route=%s physical=%u passes=%llu draws=%llu copies=%llu copy_bytes=%llu storage_draws=%llu\n",
            route,unsigned(physical),static_cast<unsigned long long>(work.passes),
            static_cast<unsigned long long>(work.direct_draws),static_cast<unsigned long long>(work.image_copies),
            static_cast<unsigned long long>(work.attachment_copy_bytes),static_cast<unsigned long long>(storage_draws));
        return result;
    };
    const auto equal=[](const Pixels &a,const Pixels &b) {return a.color==b.color && a.exact==b.exact && a.depth==b.depth;};
    for(bool linear:{false,true}) {
        g_gpu.local_color_pl=nullptr;if(routes.storage)*routes.storage=nullptr;
        const auto reference=render(make_scene(linear),"portable",true);
        if(routes.local) {
            g_gpu.local_color_pl=routes.local;
            need(equal(reference,render(make_scene(linear),"local",true)),"local sprites match exact portable color and both depth planes");
        }
        if(routes.saved) {
            g_gpu.local_color_pl=nullptr;*routes.storage=routes.saved;
            need(equal(reference,render(make_scene(linear),"interlock",true)),
                "storage sprites match point/bilinear addressing, wraps, modes and alpha extrapolation");
        }
    }
    // A changed narrow sprite repairs only the old/new footprint. Its
    // overlapping stationary layers still see the same ordered destination.
    g_gpu.local_color_pl=nullptr;if(routes.storage)*routes.storage=nullptr;
    auto first=make_scene(true),moved=make_scene(true,8);
    const auto expected=render(moved,"portable",false);
    for(unsigned path=0;path<3;++path) {
        if((path==1 && !routes.local) || (path==2 && !routes.saved))continue;
        g_gpu.local_color_pl=path==1 ? routes.local : nullptr;
        if(routes.storage)*routes.storage=path==2 ? routes.saved : nullptr;
        const char *name=path==0 ? "portable" : path==1 ? "local" : "interlock";
        render(first,name,false);
        const auto repaired=render(moved,name,false,first.get());
        need(equal(expected,repaired),"bounded CT24 damage replay equals a complete portable repaint");
        const auto damage=moved->changed_bounds(*target);
        need(damage && std::uint64_t((*damage)[2])*(*damage)[3]<w*h,
            "changed sprite repairs a bounded old/new footprint");
    }
    if(!routes.saved)std::puts("SKIP CT24 sprite storage Interlock: pipeline unavailable; portable/local pixels checked.");
    std::puts("PASS CT24 sprite routes: exact RGB, preserved alpha, independent raw/D32, sampling, wraps and ordered damage.");
}
} // namespace pc_material_test
