"""The single production compiler from authenticated EE translation to native C++."""
from contextlib import contextmanager
import importlib
from pathlib import Path
import sys


@contextmanager
def native_tool_imports(directory):
    """Keep a SOURCE checkout's transform imports within its source boundary."""
    names = {path.stem for path in directory.glob('*.py')}
    previous = {name: sys.modules.pop(name) for name in names if name in sys.modules}
    search = sys.path[:]
    try:
        sys.path.insert(0, str(directory))
        yield
    finally:
        sys.path[:] = search
        for name in names:
            sys.modules.pop(name, None)
        sys.modules.update(previous)


def read_translation(raw, elf):
    """Read the bound retail input for either a full or a selective native plan."""
    from aot_stage import (FileInventory, RAW_RECEIPT, file_hashes, parse_binding, plain_path, read_inputs,
                           require_retail_elf, sha)
    raw = plain_path(raw).resolve()
    original = read_inputs(raw)
    if RAW_RECEIPT not in original:
        raise ValueError('raw translation producer receipt missing')
    raw_proof = original.pop(RAW_RECEIPT)
    provenance = parse_binding(raw_proof)
    original = FileInventory(original)
    image = require_retail_elf(plain_path(elf).read_bytes())
    if (provenance.get('format') != 'at1-raw-ee-translation-v1' or
            provenance.get('files') != file_hashes(original) or
            provenance.get('inputs', {}).get('elf') != sha(image)):
        raise ValueError('raw translation producer/inventory binding drift')
    return raw, original, provenance, raw_proof


def validate_boot(files, elf, expected_sha):
    from aot_stage import plain_path
    from native_sources import engine_tool
    verifier = engine_tool('tkte_dispatch')
    image = verifier.describe(plain_path(elf).read_bytes())
    if image['sha256'] != expected_sha:
        raise ValueError('ELF changed during native compilation')
    verifier.check_dispatch(files, files.__getitem__, image)


def compile_native_sources(raw, elf, runtime, *, translator=None, entries=None, run=None,
                           through=None, project=None, cache=None):
    """Compile an admitted raw inventory; transforms cannot publish intermediate products."""
    project = Path(project) if project is not None else Path(__file__).resolve().parents[1]
    with native_tool_imports(project / 'tools'):
        from aot_stage import (Compilation, NATIVE_STAGES, RAW_RECEIPT,
                               frozen_files, matches_inputs, source_inventory, validate_compilation_record)
        from native_plan import GENERATED_STAGES, generate_native
        raw, original, provenance, raw_proof = read_translation(raw, elf)
        if through is not None and through not in NATIVE_STAGES:
            raise ValueError('unknown native compilation stage: ' + through)
        selected = NATIVE_STAGES if through is None else NATIVE_STAGES[:NATIVE_STAGES.index(through) + 1]
        compilation = Compilation(original, provenance, source_inventory(project), origin=raw)
        files, generated = generate_native(selected, original, provenance, elf, translator, entries,
                                           stages=selected, run=run, cache=cache)
        compilation.files = files
        for mode in selected:
            if mode in GENERATED_STAGES:
                compilation.stages[mode] = generated[mode]
                continue
            instrumenter = importlib.import_module('instrument_' + mode + '_units')
            options = {'runtime': runtime} if mode == 'resource' else {}
            if mode == 'authored_effect':
                options['original'] = compilation.original

            def produce():
                updated, metadata = instrumenter.transform(compilation.files, elf, **options)
                return frozen_files(updated, previous=compilation.files), metadata

            # Authored effects inspect raw scopes as well as the transformed
            # units. Identical generated files alone cannot prove those scopes.
            inputs = provenance['files'] if mode == 'authored_effect' else None
            compilation.files, metadata = (produce() if cache is None else
                cache.run(mode, compilation.files, produce, producer=inputs))
            stage = {**metadata, 'native_plan': generated[mode]}
            if mode == 'screen':
                # The transform reads the ELF and preceding units. Bind its C++
                # consumers from this run's inventory even when reusing the delta.
                stage['module_sources'] = {name: compilation.sources[name] for name in instrumenter.MODULES}
            compilation.stages[mode] = stage
        if not matches_inputs(raw, {**original, RAW_RECEIPT: raw_proof}):
            raise ValueError('generated input changed during translation')
        validate_compilation_record(compilation.record, complete=through is None)
        # Check the final bytes, including cached transformations, before publication.
        validate_boot(compilation.files, elf, provenance['inputs']['elf'])
        if source_inventory(project) != compilation.sources:
            raise ValueError('native compilation source changed during translation')
        if cache is not None:
            cache.verify()
        return compilation



def main():
    import argparse
    import os
    from aot_stage import NATIVE_STAGES, fresh_compilation_output
    parser = argparse.ArgumentParser(description=__doc__)
    for name, variable in (('input', 'AT1_GENERATED'), ('elf', 'AT1_ELF'),
                           ('translator', 'AT1_TRANSLATOR'), ('entries', 'AT1_ENTRIES')):
        default = os.environ.get(variable) or None
        parser.add_argument('--' + name, type=Path, default=default, required=default is None,
                            help=f'path (default: ${variable}; explicit option overrides it)')
    parser.add_argument('--output', type=Path, required=True, help='fresh, disjoint output directory')
    parser.add_argument('--runtime', type=Path, default=Path(__file__).resolve().parents[1] / 'upstream/runtime')
    parser.add_argument('--through', choices=NATIVE_STAGES,
                        help='diagnostic prefix of the same production compiler')
    args = parser.parse_args()
    try:
        fresh_compilation_output(args.output, args.input)
        result = compile_native_sources(args.input, args.elf, args.runtime, translator=args.translator,
                                        entries=args.entries, through=args.through)
        result.write(args.output)
    except (OSError, ValueError) as error:
        print(f'[native-compilation] {error}', file=sys.stderr)
        return 1
    print(f'Compiled {len(result.files)} files through {next(reversed(result.stages))}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
