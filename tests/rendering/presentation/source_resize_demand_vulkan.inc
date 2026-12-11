// Resize demand is about transferred planes. A held publication and an
// unrelated color sharing depth are not requests for the old physical color.
namespace pc_material_test {
namespace source_resize_test {
void demand() {
    namespace output=source_depth_test::output;
    constexpr unsigned w=width,h=height,pixels=w*h;
    constexpr unsigned poison=0xa7654321u,replacement=0x9b3172a4u;
    struct Case {const char *name;bool read,color,depth;};
    constexpr std::array cases{
        Case{"replaced",false,true,true},Case{"earlier-reader",true,true,true},
        Case{"depth-transfer",false,true,false},Case{"color-transfer",false,false,true}};
    for(const auto scenario:cases) {
        initialize(PSMCT24,w,h,PSMZ16S);
        auto *old=SC.target().gen.get();
        auto sibling=make_gen(w,h,w,h,false);
        sibling->depth_owner=old->depth_owner;sibling->depth=old->depth;
        auto first=source_depth_test::recipe(0,w,h),second=source_depth_test::recipe(1,w,h);
        const auto layout=authored_scene::layout.load();
        first->layout_generation=second->layout_generation=layout;
        first->continuity=second->continuity=LV.motion_epoch;
        auto encoder=at1VkBeginEncoding(g_device);
        clear(encoder,*old,poison);clear(encoder,*sibling,poison);
        old->motion.reset();old->published_scene.reset();old->requires_visual_scene=true;
        old->defer_visual(first);sibling->defer_visual(second);
        need(scene_picture({fixture_color,w,h,91},true).width==w,"select lazy source before resize");
        const auto sealed=scene_seal_texture();
        need(bool(sealed),"retain publication-only color lease");
        scene_prepare();
        need(scene_encode(encoder,~0u),"publish the source recipe before resize");
        auto publication=take_visual_scene(91,layout,1);
        need(publication && publication->scene && !publication->source_pixels_current,
             "held publication owns a recipe without physical source pixels");
        submit(encoder);

        // The real reader is queued before the resize. It must remain valid
        // even though the next target overwrites both of its transferred planes.
        SceneColorRead reader;
        if(scenario.read) {
            reader=scene_read_color(fixture_color);
            need(bool(reader),"queue the old physical color consumer");
        }
        scene_extent(2*w,2*h,w,h);
        auto *next=demand_chart(*old);
        need(next!=old && next->w==2*int(w) && next->h==2*int(h),"demand a distinct native chart");
        auto &replace=push_op(LOp::Draw,next);
        replace.clear=scenario.color && scenario.depth;
        replace.clear_color=scenario.color;
        replace.clear_depth=scenario.depth;
        replace.clear_rgba=replacement;
        replace.surface_layout.color=scenario.color;
        replace.surface_layout.depth=scenario.depth;
        scene_prepare();
        encoder=at1VkBeginEncoding(g_device);
        BattleGpuWork source;
        {
            output::Measure measure;
            need(scene_encode(encoder,~0u),"encode resize and its actual plane consumers");
            source=measure.work;
        }
        const vulkan_test::Readback old_pixels(g_device,pixels*4);
        copy_to_buffer(encoder,old->color,old_pixels.get(),{w,h,1},{0,w*4,h});
        next->depth_owner->ensure_integer(encoder,2*w,2*h,next->depth);
        const vulkan_test::Readback new_pixels(g_device,12*pixels*4);
        copy_planes(encoder,new_pixels.get(),std::array{next->color,next->depth_owner->integer,next->depth},2*w,2*h,2);

        // Retaining the recipe still permits the old published image to be
        // displayed after the physical source and destination changed charts.
        const auto target=output::target(w,h,layout);
        need(publication->scene->record_at(1,encoder,*target),"display old lazy publication after resize");
        const auto *paint=dynamic_cast<const OwnedScene::TargetPaint *>(target->recording.get());
        auto *planes=paint ? paint->planes.get() : nullptr;
        need(planes && planes->depth_owner,"old visual output owns its depth");
        planes->depth_owner->ensure_integer(encoder,w,h,target->depth());
        const vulkan_test::Readback shown_pixels(g_device,3*pixels*4);
        copy_planes(encoder,shown_pixels.get(),std::array{target->color(),planes->depth_owner->integer,target->depth()},w,h,2);
        submit(encoder);
        std::array<unsigned,pixels> prior{};
        std::array<unsigned,12*pixels> result{};
        std::array<unsigned,3*pixels> shown{};
        need(old_pixels.read(sizeof prior,prior.data(),last_submission) &&
             new_pixels.read(sizeof result,result.data(),last_submission) &&
             shown_pixels.read(sizeof shown,shown.data(),last_submission),"read all resized and retained planes");
        const bool color_consumed=scenario.read || !scenario.color;
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            const auto i=y*w+x,color=source_depth_test::rgba(0,x,y,w,h),z=source_depth_test::raw(0,x,y,w,h);
            need(prior[i]==(color_consumed ? color : poison),
                 "resize materialized an unread old color or lost an earlier physical reader");
            need(shown[i]==color && shown[i+pixels]==z && shown[i+2*pixels]==std::bit_cast<unsigned>(z*depth_unit),
                 "old publication lost its authored RGBA, R32 or D32 after resize");
        }
        constexpr unsigned resized_pixels=4*pixels;
        for(unsigned y=0;y<2*h;++y)for(unsigned x=0;x<2*w;++x) {
            const auto i=y*(2*w)+x;
            const auto color=scenario.color ? replacement : source_depth_test::rgba(0,x/2,y/2,w,h);
            const auto z=scenario.depth ? 0u : source_depth_test::raw(1,x/2,y/2,w,h);
            need(result[i]==color && result[i+resized_pixels]==z &&
                 result[i+2*resized_pixels]==std::bit_cast<unsigned>(z*depth_unit),
                 "resize must transfer the requested color and newest shared depth independently");
        }
        if(scenario.color && scenario.depth)
            need(source.direct_draws==unsigned(scenario.read),
                 "complete resize replacement executed an unconsumed source draw");
        source_depth_test::report(scenario.name,source);
    }
    std::puts("PASS resize demand: publication leases, shared depth, real earlier reads and independent transfers preserve every plane");
}
} // namespace source_resize_test
} // namespace pc_material_test
