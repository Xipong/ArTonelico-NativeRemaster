#!/usr/bin/env python3
"""Find current production owners, contracts and targeted checks (no build needed)."""

import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
REGISTRY = "config/code-owners.json"
MAP = "docs/PROJECT_MAP.md"
ROLES = ("owners", "adapters", "consumers")
ROLE_NAMES = {"owners": "Owner", "adapters": "Source adapter", "consumers": "Consumer"}
SOURCE_SCOPES = (
    "native", "src", "upstream/runtime/engine", "upstream/runtime/host",
    "upstream/runtime/runtime/include", "upstream/runtime/runtime/src",
    "upstream/runtime/recomp", "tools",
)
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".py", ".wgsl", ".rs"}
EXCLUDED = {"vendor", "third_party", "third-party", "external", "generated", "build", "__pycache__"}
SYMBOL = re.compile(r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*\Z", re.ASCII)


def load_registry(root):
    return json.loads((root / REGISTRY).read_text(encoding="utf-8"))["domains"]


def mirror_maps():
    """Use the same source inventory as the builder/exporter."""
    import native_sources
    return (
        {src: "upstream/runtime/" + dst for src, dst in native_sources.tracked_mirrors().items()},
        {src: "upstream/runtime/" + dst for src, dst in native_sources.embedded_sources().items()},
    )


def words(value):
    return tuple(re.findall(r"[^\W_]+", value.casefold()))


def alias_score(query, alias):
    query_words = words(query)
    alias_words = words(alias)
    if not query_words or not alias_words:
        return 0
    if query_words == alias_words:
        return 100 + len(alias_words)
    n = len(alias_words)
    if any(query_words[i:i + n] == alias_words for i in range(len(query_words))):
        return n * 4
    return 0


def iter_entries(domain):
    for role in ROLES:
        for entry in domain[role]:
            yield role, entry


def routes(domains, query, *, symbols_only=False):
    """Literal aliases and registered symbols, not natural-language inference."""
    scores = []
    for domain in domains:
        symbol_score = max((
            {"owners": 1000, "adapters": 950, "consumers": 900}[role]
            for role, entry in iter_entries(domain)
            for name in entry.get("symbols", [])
            if query == name or query == name.split("::")[-1]
        ), default=0)
        aliases = [] if symbols_only else [domain["id"], *domain["aliases"]]
        score = symbol_score or sum(alias_score(query, alias) for alias in aliases)
        if score:
            scores.append((score, domain))
    # Preserve the explicit registry order when scores tie.
    return [domain for _, domain in sorted(scores, key=lambda item: -item[0])]


def exact_symbol(name):
    return re.compile(r"(?<!\w)" + re.escape(name) + r"(?!\w)")


def link(target, *, from_docs_directory=False):
    label = target
    # Labels retain complete project paths; destinations are relative to docs/.
    if from_docs_directory:
        dest = target.removeprefix("docs/") if target.startswith("docs/") else "../" + target
    else:
        dest = target
    return f"[`{label}`]({dest})"


def entry_text(entry, *, markdown=False):
    path = entry["path"]
    rendered = link(path, from_docs_directory=True) if markdown else path
    if entry.get("symbols"):
        rendered += " :: " + ", ".join(
            f"`{name}`" if markdown else name for name in entry["symbols"]
        )
    return rendered


def generate_map(domains):
    lines = [
        "# Карта Ar tonelico Native Remaster",
        "",
        "[Направление проекта](../PROJECT_DIRECTION.md) · [Release scope](RELEASE_SCOPE.md) · "
        "[Сборка](../SOURCE-BUILD.md) · [Проверки](testing/portable-validation.md)",
        "",
        "## Что исполняется",
        "",
        "Embedded PLAYER → SDL2 host / clock → EE AOT и нативные игровые операции → "
        "source adapters и ещё живой GIF/DMA/GS ABI → WGPU scene/material renderer → presentation.",
        "Нативные ресурсы, UI, ввод и звук имеют собственных потребителей; ISO нужен для "
        "офлайн-импорта, не для запуска. Нативный draw не удаляет исходный ABI, а PCM-вывод не удаляет SPU2.",
        "Игровые тики, новые изображения, успешные presents и физическая развёртка — разные метрики.",
        "",
        "## Найти владельца",
        "",
        "Локально, без сборки/сети: `python tools/locate.py render`, `python tools/locate.py \"мерцание трава\"`, "
        "`python tools/locate.py --symbol LiveSubmissions`, `python tools/locate.py --tests presentation`.",
        "Реестр [config/code-owners.json](../config/code-owners.json) хранит RU/EN aliases, "
        "канонические entry points, адаптеры, потребителей, контракты и ближайшие проверки.",
        "Эта карта генерируется: правь реестр, затем `python tools/locate.py --write-map` и "
        "`python tools/locate.py --check`. Номера строк не являются контрактом.",
        "Точные runtime-зеркала и композиция shader fragments определяются "
        "`tools/native_sources.py`; навигатор показывает только канонические пути, а `--mirrors` "
        "добавляет точные runtime mappings из общего источника.",
        "Windows CI вызывает штатный build driver; workflow в `.github/workflows/` входит в Git, не в SOURCE ZIP.",
        "",
        "<!-- Generated from config/code-owners.json. Do not edit owner routes manually. -->",
    ]
    for domain in domains:
        lines += ["", f"### {domain['id']} — {domain['label']}", ""]
        for role, title in zip(ROLES, ("Владельцы", "Адаптеры", "Потребители")):
            if domain[role]:
                lines.append(f"- **{title}:** " + "; ".join(
                    entry_text(entry, markdown=True) for entry in domain[role]
                ) + ".")
        lines.append("- **Контракт:** " + "; ".join(link(p, from_docs_directory=True) for p in domain["contracts"]) + ".")
        lines.append("- **Проверки:** " + "; ".join(link(p, from_docs_directory=True) for p in domain["tests"]) + ".")
    lines += [
        "",
        "## Где НЕ искать владельца",
        "",
        "- Generated AOT, private captures, retail inputs, сборки, исторические recovery "
        "и private runtime snapshots — не канонические исходники. Для AOT меняй source transform "
        "и соблюдай порядок `NATIVE_TRANSFORMS`.",
        "- Runtime-зеркала не редактируй вручную; используй `python tools/native_sources.py --sync`. "
        "Runtime-only код host/engine/render/audio редактируется на месте. "
        "Точные соответствия определяет общий mapping.",
        "- Vendor и тестовые reference implementations/fixtures — не production owners. "
        "Не изменяй их вместо исправления реально исполняемого потребителя.",
        "- Не считай пропуск retail/SDK fixtures успешным тестом; Windows PLAYER и игровой "
        "прогон остаются отдельной проверкой. Полные receipts и история принадлежат Git/PR или private storage.",
        "",
    ]
    return "\n".join(lines)


def project_path(root, value):
    if not isinstance(value, str) or not value or "\\" in value:
        raise ValueError(f"invalid repository path: {value!r}")
    rel = Path(value)
    if rel.is_absolute() or ".." in rel.parts or rel.as_posix() != value.rstrip("/"):
        raise ValueError(f"invalid repository path: {value!r}")
    path = root / rel
    if not path.resolve().is_relative_to(root.resolve()):
        raise ValueError(f"path escapes repository: {value}")
    return path


def check_registry(root, domains, mirrors):
    # Directory routes must actually own tracked files (not a leftover empty
    # build directory). SOURCE exports use the real local source tree instead.
    tracked = None
    if (root / ".git").exists():
        result = subprocess.run(
            ["git", "ls-files", "-z"], cwd=root, check=True, stdout=subprocess.PIPE
        )
        tracked = set(result.stdout.decode("utf-8").split("\0"))
    errors = []
    ids = set()
    for domain in domains:
        ident = domain["id"]
        if ident in ids or not re.fullmatch(r"[a-z][a-z0-9-]+", ident):
            errors.append(f"duplicate or invalid domain: {ident}")
        ids.add(ident)
        aliases = [words(alias) for alias in domain["aliases"]]
        if not all(aliases) or len(aliases) != len(set(aliases)):
            errors.append(f"{ident}: duplicate or empty aliases")
        if not domain["owners"] or not domain["contracts"] or not domain["tests"]:
            errors.append(f"{ident}: owner, contract and test routes are required")
        seen = set()
        for role, entry in iter_entries(domain):
            value = entry["path"]
            if value.rstrip("/") in seen:
                errors.append(f"{ident}: duplicate route {value}")
            seen.add(value.rstrip("/"))
            try:
                path = project_path(root, value)
                if not path.exists():
                    errors.append(f"{ident}: missing {role} path {value}")
                    continue
                if path.is_dir() and tracked is not None and not any(
                    tracked_path.startswith(value.rstrip("/") + "/") for tracked_path in tracked
                ):
                    errors.append(f"{ident}: directory route has no tracked source files {value}")
                if value in mirrors.values():
                    errors.append(f"{ident}: {value} is a mirror, route to its canonical source")
                symbols = entry.get("symbols", [])
                if symbols and not path.is_file():
                    errors.append(f"{ident}: symbols require a file: {value}")
                    continue
                if len(symbols) != len(set(symbols)):
                    errors.append(f"{ident}: duplicate symbols in {value}")
                if symbols:
                    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
                    for symbol in symbols:
                        pattern = exact_symbol(symbol) if SYMBOL.fullmatch(symbol) else None
                        if not pattern or not any(
                            pattern.search(line) and definition_like(lines, i, symbol)
                            for i, line in enumerate(lines, 1)
                        ):
                            errors.append(f"{ident}: missing symbol definition candidate {value} :: {symbol}")
            except (ValueError, OSError) as exc:
                errors.append(f"{ident}: {exc}")
        for kind in ("contracts", "tests"):
            paths = domain[kind]
            if len(paths) != len(set(paths)):
                errors.append(f"{ident}: duplicate {kind} routes")
            for value in paths:
                try:
                    path = project_path(root, value)
                    if not path.is_file():
                        errors.append(f"{ident}: missing {kind} file {value}")
                    if kind == "tests" and (not value.startswith("tests/") or path.suffix != ".py"):
                        errors.append(f"{ident}: invalid test runner {value}")
                except (ValueError, OSError) as exc:
                    errors.append(f"{ident}: {exc}")
    return errors


def check(root, domains):
    import native_sources
    mirrors, _ = mirror_maps()
    errors = check_registry(root, domains, mirrors)
    if not (root / MAP).is_file() or (root / MAP).read_text(encoding="utf-8") != generate_map(domains):
        errors.append(f"stale or missing {MAP}; run python tools/locate.py --write-map")
    errors.extend(native_sources.check(root))
    return errors


def relevant_scope(path):
    parts = Path(path).parts
    return not (set(parts) & EXCLUDED) and Path(path).suffix.lower() in SOURCE_SUFFIXES


def candidate_lines(root, query, scopes):
    """Only tracked files in Git; a SOURCE export has no .git, so use bounded paths."""
    scopes = list(dict.fromkeys(scope.rstrip("/") for scope in scopes))
    if (root / ".git").exists():
        result = subprocess.run(
            ["git", "grep", "-n", "-I", "-F", "-e", query, "--", *scopes],
            cwd=root, text=True, encoding="utf-8", errors="replace",
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        if result.returncode not in (0, 1):
            raise RuntimeError(result.stderr.strip() or "git grep failed")
        for row in result.stdout.splitlines():
            path, line, content = row.split(":", 2)
            if relevant_scope(path):
                yield path, int(line), content
        return
    files = set()
    for scope in scopes:
        path = root / scope
        files.update(path.rglob("*") if path.is_dir() else [path])
    for path in sorted(files):
        rel = path.relative_to(root).as_posix()
        if not relevant_scope(rel) or not path.is_file() or path.is_symlink():
            continue
        for index, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if query in line:
                yield rel, index, line


def definition_like(lines, index, query):
    """Heuristic for Python/C++/WGSL declarations with a body, not an AST parser."""
    symbol = query.split("::")[-1]
    line = lines[index - 1]
    if re.match(r"\s*(?://|/\*|\*|#(?!define))", line):
        return False
    # Python def/class, WGSL fn, C/C++ types/macros, or constants.
    if re.search(r"\b(?:class|struct|enum|def|fn)\s+" + re.escape(symbol) + r"\b", line):
        return not re.search(r"\b(?:class|struct|enum)\s+" + re.escape(symbol) + r"\s*;", line)
    if re.match(r"^\s*(?:#\s*define\s+)?" + re.escape(symbol) + r"\s*=", line):
        return True
    if line.lstrip().startswith("#define ") and exact_symbol(symbol).search(line):
        return True
    match = re.search(r"(?<!\w)(?:[A-Za-z_]\w*::)*" + re.escape(symbol) + r"\s*\(", line)
    if not match:
        return False
    before = line[:match.start()].strip()
    if not before or re.search(r"[=;{}().!|,]|->|\b(?:return|if|while|for|switch|throw|new)\b", before):
        return False
    # Signature can span multiple lines. Require an opening body before a semicolon;
    # declaration-only prototypes rank below definitions.
    tail = "\n".join([line[match.end():], *lines[index:index + 10]])
    depth = 1
    for i, char in enumerate(tail):
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if depth == 0:
                return bool(re.search(r"^[^;{}]*\{", tail[i + 1:]))
    return False


def symbol_hits(root, domains, query, *, include_mirrors=False, limit=12):
    mirrors, embedded = mirror_maps()
    mirror_to_source = {mirror: source for source, mirror in mirrors.items()}
    embedded_ranges = {}
    for source, target in embedded.items():
        if not (root / source).is_file() or not (root / target).is_file():
            continue
        fragment = (root / source).read_text(encoding="utf-8")
        composed = (root / target).read_text(encoding="utf-8")
        if fragment and composed.count(fragment) == 1:
            start = composed[:composed.index(fragment)].count("\n") + 1
            embedded_ranges.setdefault(target, []).append(
                (source, start, start + len(fragment.splitlines()) - 1)
            )
    owners = {entry["path"] for domain in domains for entry in domain["owners"]}
    adapters = {
        entry["path"] for domain in domains for entry in domain["adapters"]
    } - owners
    registered = routes(domains, query, symbols_only=True)
    canonical = {
        entry["path"] for domain in registered for _, entry in iter_entries(domain)
        if query in entry.get("symbols", []) or any(
            name.split("::")[-1] == query for name in entry.get("symbols", [])
        )
    }
    # Start from the registered domain and its entry points, then use the fixed
    # production scopes for alternatives. Unregistered symbols still find code.
    scope = [
        entry["path"] for domain in registered for _, entry in iter_entries(domain)
    ]
    scope.extend(SOURCE_SCOPES)
    if registered:
        scope.extend(test for domain in registered for test in domain["tests"])
    else:
        scope.append("tests")  # only unknown symbols need this fallback
    pattern = exact_symbol(query)
    lines_by_path = {}
    hits = []
    for path, line, content in candidate_lines(root, query, scope):
        if not pattern.search(content):
            continue
        if re.match(r"\s*(?://|/\*|\*|#(?!define))", content):
            continue
        if path in mirror_to_source:
            if not include_mirrors:
                continue
            role = "runtime mirror → " + mirror_to_source[path]
            rank = 3
        elif any(start <= line <= end for _, start, end in embedded_ranges.get(path, [])):
            if not include_mirrors:
                continue
            source = next(source for source, start, end in embedded_ranges[path] if start <= line <= end)
            role = "embedded fragment → " + source
            rank = 3
        elif path.startswith("tests/"):
            role = "fixture" if "/fixtures/" in path else "test"
            rank = 4
        elif path in adapters or path.startswith("tools/instrument_"):
            role = "source adapter"
            rank = 1
        elif path.startswith("tools/"):
            role = "tool"
            rank = 0 if path in canonical else 1
        else:
            role = "production"
            rank = 0
        if path not in lines_by_path:
            lines_by_path[path] = (root / path).read_text(encoding="utf-8", errors="replace").splitlines()
        definition = definition_like(lines_by_path[path], line, query)
        # Production definitions first, then source-adapter definitions, other
        # production references, runtime copies, fixture/test references.
        order = (rank if definition and rank < 2 else rank + 2,
                 0 if path in canonical else 1, 0 if definition else 1, path, line)
        hits.append((order, definition, role, path, line, content.strip()))
    hits.sort(key=lambda hit: hit[0])
    result = []
    per_path = {}
    for _, definition, role, path, line, content in hits:
        if per_path.get(path, 0) >= 2:
            continue
        per_path[path] = per_path.get(path, 0) + 1
        result.append((definition, role, path, line, content))
        if len(result) >= limit:
            break
    return result


def show_route(domain, mirrors, embedded, *, tests_only=False, query=None, include_mirrors=False):
    print(f"Domain: {domain['id']} — {domain['label']}")
    if not tests_only:
        for role, entry in iter_entries(domain):
            print(f"{ROLE_NAMES[role]}: {entry_text(entry)}")
            if include_mirrors and entry["path"] in mirrors:
                print(f"  Runtime mirror (do not edit): {mirrors[entry['path']]}")
            if include_mirrors and entry["path"] in embedded:
                print(f"  Embedded fragment in: {embedded[entry['path']]}")
        print("Contract: " + ", ".join(domain["contracts"]))
    print("Tests: " + ", ".join(domain["tests"]))
    if not tests_only:
        names = [name for entry in domain["owners"] for name in entry.get("symbols", [])]
        exact_entries = [entry for _, entry in iter_entries(domain) if any(
            name == query or name.split("::")[-1] == query for name in entry.get("symbols", [])
        )]
        if exact_entries or names:
            symbol = query if exact_entries else names[0]
            paths = [entry["path"] for entry in exact_entries or domain["owners"]]
            print(f"Search next: git grep -n -F -e {shlex.quote(symbol)} -- " + " ".join(map(shlex.quote, paths)))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--symbol", metavar="NAME", help="find exact symbol definitions and references")
    mode.add_argument("--tests", metavar="DOMAIN", help="show closest test suites")
    mode.add_argument("--check", action="store_true", help="validate routes, generated map and mirrors")
    mode.add_argument("--write-map", action="store_true", help="regenerate docs/PROJECT_MAP.md")
    parser.add_argument("--mirrors", action="store_true", help="include runtime mirrors and embedded fragments")
    parser.add_argument("query", nargs="*", help="domain, RU/EN symptoms or registered symbol")
    args = parser.parse_args(argv)
    if args.query and (args.symbol or args.tests or args.check or args.write_map):
        parser.error("choose a query or one option")
    if not (args.query or args.symbol or args.tests or args.check or args.write_map):
        parser.error("provide a domain, symptom or option")
    if args.mirrors and (args.check or args.write_map or args.tests):
        parser.error("--mirrors requires a domain, symptom or --symbol")
    if args.symbol and not SYMBOL.fullmatch(args.symbol):
        parser.error("--symbol expects an identifier, optionally qualified with ::")
    try:
        domains = load_registry(ROOT)
        if args.check:
            errors = check(ROOT, domains)
            if errors:
                print("\n".join(errors), file=sys.stderr)
                return 1
            print(f"Owner routes, generated map and mirror identity OK ({len(domains)} domains)")
            return 0
        if args.write_map:
            (ROOT / MAP).write_text(generate_map(domains), encoding="utf-8", newline="\n")
            return 0
        mirrors, embedded = mirror_maps()
        query = args.symbol or args.tests or " ".join(args.query)
        matched = routes(domains, query, symbols_only=bool(args.symbol))
        for i, domain in enumerate(matched[:3]):
            if i:
                print()
            show_route(domain, mirrors, embedded, tests_only=bool(args.tests), query=query, include_mirrors=args.mirrors)
        if len(matched) > 3:
            print("Other matching domains: " + ", ".join(d["id"] for d in matched[3:]))
        if args.symbol or (not matched and not args.tests and SYMBOL.fullmatch(query)):
            hits = symbol_hits(ROOT, domains, query, include_mirrors=args.mirrors)
            if hits:
                if matched:
                    print()
                print("Symbol candidates (definition heuristic; tracked source, vendor excluded):")
                for definition, role, path, line, content in hits:
                    kind = "definition candidate" if definition else "reference"
                    print(f"  {kind} [{role}] {path}:{line}: {content[:140]}")
                return 0
            if args.symbol:
                print(f"No exact production/test symbol found: {query}", file=sys.stderr)
                return 1
        if not matched:
            print("No matching route; try a listed domain, RU/EN alias or --symbol.", file=sys.stderr)
            print("Domains: " + ", ".join(d["id"] for d in domains), file=sys.stderr)
            return 1
        return 0
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"locate: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
