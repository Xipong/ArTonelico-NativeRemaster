"""Exact world release membership without changing authored FIFO records."""
from native_fixture_build import NativeProgram, WARNINGS, run_native


lookup = NativeProgram(
    ('tests/rendering/resources/world_retirement_lookup_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render', 'upstream/runtime/runtime/include'),
    flags=('-O2', *WARNINGS), sanitize_env='AT1_UI_SANITIZE', timeout=60,
).fixture()


def test_world_retirement_membership(lookup):
    run_native(lookup, expect=('PASS retirement lookup parity',))


publications = NativeProgram(
    ('tests/rendering/resources/world_retirement_publications_cpu.cpp',
     'upstream/runtime/runtime/src/render/gpu/scene/world_source.cpp'),
    includes=('upstream/runtime/runtime/src', 'upstream/runtime/runtime/include', 'native',
              'upstream/runtime/engine/include', 'upstream/runtime/core/engine/vulkan/include'),
    flags=('-O0', *WARNINGS, '-Wno-missing-field-initializers', '-ffunction-sections', '-fdata-sections', '-pthread'),
    link=('-Wl,--gc-sections',), sanitize_env='AT1_UI_SANITIZE', timeout=120,
).fixture()


def test_world_publication_retirement(publications):
    run_native(publications, expect=('PASS world publication retirement',))


visual_owners = NativeProgram(
    ('tests/rendering/resources/visual_owner_retirement_cpu.cpp',
     'upstream/runtime/runtime/src/render/queue.cpp'),
    includes=('upstream/runtime/runtime/src', 'upstream/runtime/runtime/include', 'native',
              'upstream/runtime/engine/include', 'upstream/runtime/core/engine/vulkan/include'),
    flags=('-O0', *WARNINGS, '-Wno-missing-field-initializers', '-ffunction-sections', '-fdata-sections', '-pthread'),
    link=('-Wl,--gc-sections',), sanitize_env='AT1_UI_SANITIZE', timeout=120,
).fixture()


def test_source_visual_owner_retirement(visual_owners):
    run_native(visual_owners, expect=('PASS visual owner retirement',))
