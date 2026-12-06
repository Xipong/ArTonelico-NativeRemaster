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
];
