const FIXTURE_PROGRAMS: &[(&str, &[Entry])] = &[
    ("FixtureDescriptorAdmission", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("fs", "fixtures/descriptor_material.frag", &[
            (0, 1, "SAMPLED_IMAGE"), (0, 4, "SAMPLER"), (0, 7, "UNIFORM_BUFFER"),
        ]),
    ]),
    ("FixtureRetainedState", &[
        shader("vs", "fixtures/prepared_vertex.vert", &[]),
        shader("low", "fixtures/retained_low.frag", &[(0, 0, "UNIFORM_BUFFER")]),
        shader("high", "fixtures/retained_high.frag", &[(1, 0, "UNIFORM_BUFFER")]),
    ]),
    ("FixtureComputeStep", &[
        shader("step", "fixtures/step.comp", &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER")]),
    ]),
    ("FixtureComputeGrouped", &[
        shader("step", "fixtures/step_grouped.comp", &[
            (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"),
        ]),
        shader("twice", "fixtures/step_twice.comp", &[
            (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"),
        ]),
    ]),
    ("FixtureBufferWrite", &[
        shader("run", "fixtures/buffer_write.comp", &[(0, 0, "STORAGE_BUFFER")]),
    ]),
    ("FixtureBufferRead", &[
        shader("run", "fixtures/buffer_read.comp", &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER")]),
    ]),
    ("FixtureImageWrite", &[
        shader("run", "fixtures/image_write.comp", &[(0, 0, "STORAGE_IMAGE")]),
    ]),
    ("FixtureImageRead", &[
        shader("run", "fixtures/image_read.comp", &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER")]),
    ]),
    ("FixtureReplayRead", &[
        shader("sample", "fixtures/replay_read.comp", &[
            (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "STORAGE_BUFFER"),
        ]),
    ]),
    ("FixtureRecycleRead", &[
        shader("recycle_check", "fixtures/recycle_read.comp", &[
            (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"),
            (0, 3, "STORAGE_BUFFER"),
        ]),
    ]),
    ("FixtureDepthRead", &[
        shader("main", "fixtures/depth_read.comp", &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER")]),
    ]),
    ("FixtureDepthWrite", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("fs", "fixtures/exact_depth.frag", &[]),
    ]),
    ("FixtureTint", &[
        shader("vs", "fixtures/tint_vertex.vert", &[]),
        shader("fs", "fixtures/tint.frag", &[(0, 3, "UNIFORM_BUFFER")]),
        shader("unused_copy", "fixtures/unused_copy.comp", &[(0, 0, "STORAGE_BUFFER")]),
    ]),
    ("FixtureTintDual", &[
        shader("vs", "fixtures/tint_vertex.vert", &[]),
        shader("fs", "fixtures/tint_dual.frag", &[(0, 3, "UNIFORM_BUFFER")]),
        shader("unused_copy", "fixtures/unused_copy.comp", &[(0, 0, "STORAGE_BUFFER")]),
    ]),
    ("FixtureLocalColor", &[
        shader("vertex", "fixtures/fullscreen_repeat.vert", &[]),
        shader("blend", "fixtures/local_color.frag", &[(0, 0, "INPUT_ATTACHMENT")]),
    ]),
    ("FixtureLocalInteger", &[
        shader("vertex", "fixtures/fullscreen_repeat.vert", &[]),
        shader("blend", "fixtures/local_integer.frag", &[(0, 0, "INPUT_ATTACHMENT")]),
    ]),
    ("FixturePreparedPair", &[
        shader("vs", "fixtures/prepared_vertex.vert", &[]),
        shader("fs", "fixtures/red.frag", &[]),
    ]),
    ("FixtureStageReuse", &[
        shader("vs_0", "fixtures/tone_vertex_0.vert", &[]),
        shader("vs_1", "fixtures/tone_vertex_1.vert", &[]),
        shader("fs_0", "fixtures/tone_fragment_0.frag", &[]),
        shader("fs_1", "fixtures/tone_fragment_1.frag", &[]),
        shader("blue", "fixtures/tone_blue.frag", &[]),
    ]),
    ("FixtureMrtDepth", &[
        shader("vertex", "fullscreen.vert", &[]),
        shader("color", "fixtures/mrt_depth.frag", &[]),
        shader("depth", "fixtures/exact_depth.frag", &[]),
    ]),
    ("FixtureDynamicTint", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("fs", "fixtures/dynamic_tint.frag", &[(0, 0, "UNIFORM_BUFFER")]),
    ]),
    ("FixtureUnusedBinding", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("used", "fixtures/sampled_0.frag", &[(0, 0, "SAMPLED_IMAGE")]),
        shader("unused", "fixtures/sampled_1.frag", &[(0, 1, "SAMPLED_IMAGE")]),
        shader("depth_vs", "fixtures/sampled_depth.vert", &[]),
        shader("depth_fs", "fixtures/sampled_depth.frag", &[(0, 0, "SAMPLED_IMAGE")]),
        shader("storage_fs", "fixtures/ordered_color.frag", &[(0, 0, "STORAGE_IMAGE")]),
    ]),
    ("FixtureNoop", &[
        shader("run", "fixtures/noop.comp", &[]),
    ]),
    ("FixtureBaseline", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("fs", "fixtures/red.frag", &[]),
        shader("cs7", "fixtures/baseline_7.comp", &[(0, 0, "STORAGE_BUFFER")]),
        shader("cs31", "fixtures/baseline_31.comp", &[(0, 0, "STORAGE_BUFFER")]),
    ]),
    ("FixtureSharedLayout", &[
        shader("cs", "fixtures/shared_layout.comp", &[(0, 0, "STORAGE_BUFFER")]),
    ]),
    ("FixtureTextureSampler", &[
        shader("bc_probe", "fixtures/bc_probe.comp", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
            (1, 3, "STORAGE_BUFFER"),
        ]),
        shader("style_probe", "fixtures/style_probe.comp", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
            (1, 3, "STORAGE_BUFFER"),
        ]),
    ]),
];
