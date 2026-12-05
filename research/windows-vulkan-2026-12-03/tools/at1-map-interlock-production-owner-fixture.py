from pathlib import Path
p=Path("tests/rendering/materials/native_pc_materials_pixels.inc")
s=p.read_text()
a=s.index("void map_ordered_feedback()")
test='''void check_map_feedback_target_changes(Recipe item,const Pixels &original) {
    constexpr unsigned at=12+8*width;
    constexpr unsigned color=0x800e519au;
    const auto held=hw::scene_read_color(SC.gen->color_resource);
    const auto previous_depth=SC.gen->depth_owner;
    need(bool(held),"hold the source color through a later World write");

    const auto next_triangle=[&](unsigned z) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);
        mesh->count=3;
        mesh->vertices.resize(mesh->count);
        for (auto &vertex:mesh->vertices) {
            vertex.local[2]=z;
            vertex.extra={float(color&255u),float((color>>8)&255u),float((color>>16)&255u),float(color>>24)};
        }
        ++mesh->revision;
        item.source.geometry=std::move(mesh);
        ++item.source.frame;
        ++item.source.resource;
        ++item.source.instance;
        queue(item);
        // Keep the exact integer compare active through both owner changes.
        SC.gen->depth_owner->exact_float_view=false;
        world_depth_copies=0;
        measure_world=true;
        const auto encoder=encode(false);
        measure_world=false;
        need(!world_depth_copies,"rebound feedback continues to use live integer Z");
        return read(encoder,SC.gen->color,SC.gen->depth,width,height,SC.gen->depth_owner->integer);
    };

    const auto current=next_triangle(500);
    need(SC.gen->color!=held.texture && SC.gen->depth_owner==previous_depth,
         "a leased color forks while the World write retains its current depth owner");
    need(current.color[at]==color && current.exact[at]==500 && current.depth[at]==500*depth_unit,
         "feedback writes the new color and shared depth after the fork");

    item.state.ctx[0].native_depth+=0x100u;
    initialize_fixture_target(item.state);
    submit(encode(false));
    need(SC.gen->depth_owner!=previous_depth,"rebinding a Z resource uses a separate owner");
    const auto new_depth=next_triangle(300);
    need(new_depth.color[at]==color && new_depth.exact[at]==300 && new_depth.depth[at]==300*depth_unit,
         "feedback uses the replacement integer Z rather than the old plane with depth 500");

    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    const auto previous=read(encoder,held.texture,previous_depth->texture,width,height,previous_depth->integer);
    need(previous.color==original.color && previous.exact==current.exact && previous.depth==current.depth,
         "held color and retired depth retain their last written pixels");
    std::puts("PASS ordered map feedback after leased Color fork and Depth owner replacement.");
}

'''
s=s[:a]+test+s[a:]
a=s.index("void map_ordered_feedback()")
b=s.index("\nvoid overlapping_coverage_pixels()",a)
t=s[a:b]
t=t.replace('world_color_copies=world_depth_copies=world_raster_draws=0;',
            'world_color_copies=world_depth_copies=0;')
old='            return read(enc,SC.gen->color,SC.gen->depth,width,height,SC.gen->depth_owner->integer);'
new='''            auto pixels=read(enc,SC.gen->color,SC.gen->depth,width,height,SC.gen->depth_owner->integer);
            if (ordered && paletted && format==PSMCT32 && zfmt==PSMZ16S)
                check_map_feedback_target_changes(item,pixels);
            return pixels;'''
assert old in t
t=t.replace(old,new)
p.write_text(s[:a]+t+s[b:])
