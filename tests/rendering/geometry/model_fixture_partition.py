"""Partition authenticated model function bodies, without editing their source."""
from dataclasses import dataclass
from pathlib import Path
import re


@dataclass(frozen=True)
class ModelFunction:
    name: str
    signature: str
    body: str
    default_entry: int | None = None

    def __post_init__(self):
        if not re.fullmatch(r"[a-zA-Z_][a-zA-Z0-9_]*", self.name):
            raise ValueError(f"invalid model namespace: {self.name!r}")
        if self.signature not in ("Cpu &c", "Cpu &c,unsigned entry"):
            raise ValueError("unexpected model signature")
        if not self.body or (self.default_entry is not None and self.signature != "Cpu &c,unsigned entry"):
            raise ValueError("invalid model definition")

    def declaration(self):
        signature = self.signature
        if self.default_entry is not None:
            signature += f"={self.default_entry:#x}"
        return f"namespace {self.name} {{ using namespace ps2; void run({signature}); }}\n"

    def definition(self):
        return f"namespace {self.name} {{ using namespace ps2; void run({self.signature}) {{\n{self.body}}} }}\n"


def write_model_units(folder, functions, expected_names, *, partitions=3, stem='model_visibility'):
    """Emit every exact body once; move default arguments to its declaration only.

    The body order inside each namespace is untouched. Independent namespaces
    are placed by deterministic longest-body-first balancing, then emitted in
    the original order within each translation unit. All units remain in the
    fixture's private temporary directory and are never cached across runs.
    """
    folder = Path(folder)
    if stem not in ('model_visibility', 'shape_packet'):
        raise ValueError('unknown private model fixture family')
    functions = tuple(functions)
    names = [function.name for function in functions]
    if not functions or len(set(names)) != len(names) or set(names) != set(expected_names):
        raise ValueError("missing, duplicate or unexpected model function")
    if not 1 <= partitions <= len(functions):
        raise ValueError("invalid model partition count")
    indexed = sorted(enumerate(functions), key=lambda row: (-len(row[1].body), row[0]))
    groups = [[] for _ in range(partitions)]
    weights = [0] * partitions
    for index, function in indexed:
        target = min(range(partitions), key=lambda n: (weights[n], n))
        groups[target].append((index, function))
        weights[target] += len(function.body)
    (folder / f"{stem}_aot.inc").write_text("".join(f.declaration() for f in functions))
    sources = []
    for index, group in enumerate(groups):
        source = folder / f"{stem}_part_{index}.cpp"
        source.write_text(
            '#include "native_model_visibility_environment.hpp"\n'
            f'#include "{stem}_aot.inc"\n' +
            "".join(function.definition() for _, function in sorted(group, key=lambda row: row[0]))
        )
        sources.append(source)
    return tuple(sources)
