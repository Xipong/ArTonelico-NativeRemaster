#!/usr/bin/env python3
"""Create the identical pinned fixture used for the PR 372 renderer comparison.

Only test API spellings are adapted. The input scene, image assertions, shader
observers and benchmark driver are shared by every selected production tree.
Build the result with build_native_recording_bench.py --fixture-root OUTPUT.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[3]
BASE = 'ec19a87d10bda4c4192d66a06d89f1c8a216d92c'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def replace(path, before, after, count=1):
    text = path.read_text()
    if text.count(before) != count:
        raise ValueError(f'{path}: expected {count} occurrences of {before!r}')
    path.write_text(text.replace(before, after))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base-source', type=Path, default=ROOT,
                        help='git checkout containing the pinned main object')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    revision = subprocess.check_output(
        ['git', 'rev-parse', BASE + '^{commit}'], cwd=args.base_source, text=True).strip()
    archive = subprocess.check_output(
        ['git', 'archive', '--format=tar', revision, 'tests'], cwd=args.base_source)
    with tarfile.open(fileobj=io.BytesIO(archive)) as bundle:
        bundle.extractall(output, filter='data')
    tests = output / 'tests'
    before = {p.relative_to(output).as_posix(): sha(p)
              for p in sorted(tests.rglob('*')) if p.is_file()}
    prefix = tests / 'rendering/presentation/native_motion_prefix_vulkan.cpp'
    prefix.write_text('#include "render/gpu/scene/source.hpp"\n' + prefix.read_text())
    replace(prefix, 'std::vector<unsigned> *captured_prepared_sizes{};\n',
            'std::vector<unsigned> *captured_prepared_sizes{};\n'
            'std::vector<unsigned> *captured_world_sizes{};\n')
    observer = ('    if (captured_prepared_sizes && state && '
                'prepared_vertex_materials.contains(state->pipeline)) '
                'captured_prepared_sizes->push_back(vertices);\n')
    replace(prefix, observer, observer +
            '    if (captured_world_sizes && state && paired_repeat_modes.contains(state->pipeline))\n'
            '        captured_world_sizes->push_back(vertices*instances);\n')
    materials = tests / 'rendering/materials'
    pixels = materials / 'native_pc_materials_pixels.inc'
    replace(pixels, 'namespace pc_material_test {\n', '''namespace pc_material_test {
template<class Scratch, class Target>
decltype(auto) fixture_visual_planes(Scratch &scratch, const Target &target) {
    using namespace live;
    if constexpr(requires {scratch.planes;}) return (scratch.planes);
    else return visual_target_planes(target);
}
template<class Node>
decltype(auto) fixture_program_state(const Node &node) {
    if constexpr(requires {node.program_state();}) return node.program_state();
    else return (node.program_state);
}
''')
    replace(pixels, 'node->program_state,', 'fixture_program_state(*node),')
    for name, count in (('native_pc_materials_pixels.inc', 7),
                        ('native_ct24_sprite_pixels.inc', 1),
                        ('native_source_seed_pixels.inc', 1)):
        replace(materials / name, 'LV.replay_scratch.planes',
                'fixture_visual_planes(LV.replay_scratch,*target)', count)
    driver = ROOT / 'tests/rendering/materials/native_rigid_recording_bench.cpp'
    (materials / driver.name).write_bytes(driver.read_bytes())
    after = {p.relative_to(output).as_posix(): sha(p)
             for p in sorted(tests.rglob('*')) if p.is_file()}
    manifest = dict(base_revision=revision, generator_sha256=sha(Path(__file__)),
                    rigid_driver_sha256=sha(driver), files=after,
                    adapted={name: dict(base_sha256=before[name], sha256=digest)
                             for name, digest in after.items() if before[name] != digest})
    (output / 'fixture-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(output)


if __name__ == '__main__':
    main()
