const FIXTURE_PROGRAMS: &[(&str, &[Entry])] = &[
    ("FixtureComputeStep", &[
        Entry { name: "step", stage: "Compute", file: "fixtures/step.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER")] },
    ]),
    ("FixtureComputeGrouped", &[
        Entry { name: "step", stage: "Compute", file: "fixtures/step_grouped.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER")] },
        Entry { name: "twice", stage: "Compute", file: "fixtures/step_twice.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER")] },
    ]),
    ("FixtureBufferWrite", &[
        Entry { name: "run", stage: "Compute", file: "fixtures/buffer_write.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("FixtureBufferRead", &[
        Entry { name: "run", stage: "Compute", file: "fixtures/buffer_read.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER")] },
    ]),
    ("FixtureImageWrite", &[
        Entry { name: "run", stage: "Compute", file: "fixtures/image_write.comp", bindings: &[(0, 0, "STORAGE_IMAGE")] },
    ]),
    ("FixtureImageRead", &[
        Entry { name: "run", stage: "Compute", file: "fixtures/image_read.comp", bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER")] },
    ]),
    ("FixtureReplayRead", &[
        Entry { name: "sample", stage: "Compute", file: "fixtures/replay_read.comp", bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "STORAGE_BUFFER")] },
    ]),
    ("FixtureRecycleRead", &[
        Entry { name: "recycle_check", stage: "Compute", file: "fixtures/recycle_read.comp", bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"), (0, 3, "STORAGE_BUFFER")] },
    ]),
    ("FixtureDepthRead", &[
        Entry { name: "main", stage: "Compute", file: "fixtures/depth_read.comp", bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER")] },
    ]),
    ("FixtureDepthWrite", &[
        Entry { name: "vs", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/exact_depth.frag", bindings: &[] },
    ]),
    ("FixtureTint", &[
        Entry { name: "vs", stage: "Vertex", file: "fixtures/tint_vertex.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/tint.frag", bindings: &[(0, 3, "UNIFORM_BUFFER")] },
        Entry { name: "unused_copy", stage: "Compute", file: "fixtures/unused_copy.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("FixtureTintDual", &[
        Entry { name: "vs", stage: "Vertex", file: "fixtures/tint_vertex.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/tint_dual.frag", bindings: &[(0, 3, "UNIFORM_BUFFER")] },
        Entry { name: "unused_copy", stage: "Compute", file: "fixtures/unused_copy.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("FixtureLocalColor", &[
        Entry { name: "vertex", stage: "Vertex", file: "fixtures/fullscreen_repeat.vert", bindings: &[] },
        Entry { name: "blend", stage: "Fragment", file: "fixtures/local_color.frag", bindings: &[(0, 0, "INPUT_ATTACHMENT")] },
    ]),
    ("FixtureLocalInteger", &[
        Entry { name: "vertex", stage: "Vertex", file: "fixtures/fullscreen_repeat.vert", bindings: &[] },
        Entry { name: "blend", stage: "Fragment", file: "fixtures/local_integer.frag", bindings: &[(0, 0, "INPUT_ATTACHMENT")] },
    ]),
    ("FixturePreparedPair", &[
        Entry { name: "vs", stage: "Vertex", file: "fixtures/prepared_vertex.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/red.frag", bindings: &[] },
    ]),
    ("FixtureStageReuse", &[
        Entry { name: "vs_0", stage: "Vertex", file: "fixtures/tone_vertex_0.vert", bindings: &[] },
        Entry { name: "vs_1", stage: "Vertex", file: "fixtures/tone_vertex_1.vert", bindings: &[] },
        Entry { name: "fs_0", stage: "Fragment", file: "fixtures/tone_fragment_0.frag", bindings: &[] },
        Entry { name: "fs_1", stage: "Fragment", file: "fixtures/tone_fragment_1.frag", bindings: &[] },
        Entry { name: "blue", stage: "Fragment", file: "fixtures/tone_blue.frag", bindings: &[] },
    ]),
    ("FixtureMrtDepth", &[
        Entry { name: "vertex", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "color", stage: "Fragment", file: "fixtures/mrt_depth.frag", bindings: &[] },
        Entry { name: "depth", stage: "Fragment", file: "fixtures/exact_depth.frag", bindings: &[] },
    ]),
    ("FixtureDynamicTint", &[
        Entry { name: "vs", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/dynamic_tint.frag", bindings: &[(0, 0, "UNIFORM_BUFFER")] },
    ]),
    ("FixtureUnusedBinding", &[
        Entry { name: "vs", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "used", stage: "Fragment", file: "fixtures/sampled_0.frag", bindings: &[(0, 0, "SAMPLED_IMAGE")] },
        Entry { name: "unused", stage: "Fragment", file: "fixtures/sampled_1.frag", bindings: &[(0, 1, "SAMPLED_IMAGE")] },
    ]),
    ("FixtureNoop", &[
        Entry { name: "run", stage: "Compute", file: "fixtures/noop.comp", bindings: &[] },
    ]),
    ("FixtureBaseline", &[
        Entry { name: "vs", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "fixtures/red.frag", bindings: &[] },
        Entry { name: "cs7", stage: "Compute", file: "fixtures/baseline_7.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
        Entry { name: "cs31", stage: "Compute", file: "fixtures/baseline_31.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("FixtureSharedLayout", &[
        Entry { name: "cs", stage: "Compute", file: "fixtures/shared_layout.comp", bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("FixtureTextureSampler", &[
        Entry { name: "bc_probe", stage: "Compute", file: "fixtures/bc_probe.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"), (1, 3, "STORAGE_BUFFER")] },
        Entry { name: "style_probe", stage: "Compute", file: "fixtures/style_probe.comp", bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"), (1, 3, "STORAGE_BUFFER")] },
    ]),
];
