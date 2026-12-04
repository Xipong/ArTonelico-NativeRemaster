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
PATH_ROLES = dict(ROLE_NAMES, contracts="Contract", tests="Test")
SOURCE_SCOPES = (
    "native", "upstream/runtime/engine", "upstream/runtime/host",
    "upstream/runtime/runtime/include", "upstream/runtime/runtime/src",
    "upstream/runtime/recomp", "tools",
)
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".py", ".wgsl", ".rs"}
EXCLUDED = {"vendor", "third_party", "third-party", "external", "generated", "build", "__pycache__"}
SYMBOL = re.compile(r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*\Z", re.ASCII)


def load_registry(root):
    return json.loads((root / REGISTRY).read_text(encoding="utf-8"))["domains"]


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


def path_routes(root, domains, value):
    target = (root / value).resolve().relative_to(root.resolve()).as_posix()
    if target == ".":
        raise ValueError("--path expects a repository file or subdirectory")
    for domain in domains:
        entries = [(role, entry["path"]) for role, entry in iter_entries(domain)]
        entries.extend((role, path) for role in ("contracts", "tests") for path in domain[role])
        matches = [
            (role, path) for role, path in entries
            if target == path.rstrip("/") or path.startswith(target + "/")
            or (path.endswith("/") and target.startswith(path))
        ]
        if matches:
            yield domain, matches


def changed_paths(root, ref):
    """Effective branch/worktree changes since the merge base, including new files."""
    if not (root / ".git").exists():
        raise ValueError("--changed requires a Git checkout; use --path in a SOURCE export")

    def git(*args):
        result = subprocess.run(["git", *args], cwd=root, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, check=False)
        if result.returncode:
            raise ValueError(result.stderr.decode("utf-8", errors="replace").strip())
        return result.stdout

    commit = git("rev-parse", "--verify", "--end-of-options", ref + "^{commit}").decode().strip()
    base = git("merge-base", "HEAD", commit).decode().strip()
    # No rename detection: moving an owner affects both its old and new domain.
    tracked = git("diff", "--name-only", "--no-renames", "-z", base, "--")
    untracked = git("ls-files", "--others", "--exclude-standard", "-z")
    return base, sorted({p.decode("utf-8") for p in (tracked + untracked).split(b"\0") if p})


def changed_routes(root, domains, paths):
    """Registry candidates, deliberately not a transitive dependency analysis."""
    matched, unmapped, affected = [], [], set()
    for path in paths:
        found = list(path_routes(root, domains, path))
        if not found:
            unmapped.append(path)
            continue
        affected.update(domain["id"] for domain, _ in found)
        matched.append({"path": path, "domains": [domain["id"] for domain, _ in found]})
    return [domain for domain in domains if domain["id"] in affected], matched, unmapped


def emit_json(domains, **details):
    print(json.dumps({"domains": domains,
                      "tests": list(dict.fromkeys(path for domain in domains for path in domain.get("tests", []))),
                      **details}, ensure_ascii=False, indent=2))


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
        "[Инструкции для агентов](../AGENTS.md) · [Направление проекта](../PROJECT_DIRECTION.md) · "
        "[Условия релиза](RELEASE_SCOPE.md) · "
        "[Сборка](../SOURCE-BUILD.md) · [Проверки](testing/portable-validation.md)",
        "",
        "## Что исполняется",
        "",
        "Embedded PLAYER → SDL2 host / clock → EE AOT и нативные игровые операции → "
        "source adapters → owned native images, surfaces и draws → Vulkan renderer → presentation.",
        "Мировые авторы передают локальные сетки и материалы в постоянную сцену; "
        "владельцы вычисляют визуальное состояние на общее игровое время каждого вывода.",
        "Нативные ресурсы, UI, ввод и звук имеют собственных потребителей; ISO нужен для "
        "офлайн-импорта, не для запуска. Графический транспорт удалён; EE/IOP, IPU и SPU2 сохраняют ещё используемые игровые обязанности.",
        "Игровые тики, новые изображения, успешные presents и физическая развёртка — разные метрики.",
        "",
        "## Найти владельца",
        "",
        "- Список доменов — `python tools/locate.py`.",
        "- От симптома к владельцу — `python tools/locate.py \"мерцает худ\"`.",
        "- От символа к определению — `python tools/locate.py --symbol scene_dialogue_end`.",
        "- От файла или каталога к домену — `python tools/locate.py --path native/at1_dialogue_scene.hpp`.",
        "- От изменений ветки к владельцам — `python tools/locate.py --changed origin/main`.",
        "- Ближайшие проверки — `python tools/locate.py --tests presentation`.",
        "- Структурированный ответ для агента — добавь `--json` к поиску.",
        "",
        "`--changed` сравнивает рабочее дерево с общей базой ветки и указанной ревизии, "
        "учитывает новые неигнорируемые файлы и показывает пути без маршрута. "
        "Это кандидаты для проверки по реестру, не полный граф зависимостей: потребителей проверь в коде.",
        "",
        "Маршруты хранятся в [config/code-owners.json](../config/code-owners.json). После изменения реестра "
        "обнови карту через `python tools/locate.py --write-map` и проверь её через `python tools/locate.py --check`.",
        "",
        "<!-- Generated from config/code-owners.json. Do not edit owner routes manually. -->",
        "",
        "## Домены",
        "",
    ]
    lines.extend(f"- [`{domain['id']}`](#{domain['id']}) — {domain['label']}" for domain in domains)
    for domain in domains:
        lines += ["", f"<a id=\"{domain['id']}\"></a>", "", f"### {domain['label']}", ""]
        for role, title in zip(ROLES, ("Владельцы", "Адаптеры", "Потребители")):
            if domain[role]:
                lines.append(f"- **{title}:** " + "; ".join(
                    entry_text(entry, markdown=True) for entry in domain[role]
                ) + ".")
        lines.append("- **Контракт:** " + "; ".join(link(p, from_docs_directory=True) for p in domain["contracts"]) + ".")
        lines.append("- **Проверки:** " + "; ".join(link(p, from_docs_directory=True) for p in domain["tests"]) + ".")
    lines += [
        "",
        "## Размещение исходников",
        "",
        "- `native/` — адаптеры и нативные подсистемы игры.",
        "- `upstream/runtime/host/` — окно, ввод, настройки, часы и вывод; `upstream/runtime/engine/` — сцена и материалы.",
        "- `upstream/runtime/runtime/` — исполнение исходной логики, транспорт данных и GPU-потребители.",
        "- `tools/` — сборка, преобразования AOT и импорт ресурсов; `tests/` — проверки и эталонные реализации.",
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


def check_registry(root, domains):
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
                if path.is_dir() != value.endswith("/"):
                    errors.append(f"{ident}: directory routes must end with / and file routes must not: {value}")
                if path.is_dir() and tracked is not None and not any(
                    tracked_path.startswith(value.rstrip("/") + "/") for tracked_path in tracked
                ):
                    errors.append(f"{ident}: directory route has no tracked source files {value}")
                symbols = entry.get("symbols", [])
                if symbols and not path.is_file():
                    errors.append(f"{ident}: symbols require a file: {value}")
                    continue
                if len(symbols) != len(set(symbols)):
                    errors.append(f"{ident}: duplicate symbols in {value}")
                if symbols:
                    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
                    for symbol in symbols:
                        pattern = exact_symbol(symbol.split("::")[-1]) if SYMBOL.fullmatch(symbol) else None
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
    errors = check_registry(root, domains)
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


def symbol_hits(root, domains, query, *, limit=12):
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
    leaf = query.split("::")[-1]
    pattern = exact_symbol(query)
    leaf_pattern = exact_symbol(leaf)
    lines_by_path = {}
    hits = []
    for path, line, content in candidate_lines(root, leaf, scope):
        # A registered qualified name can be declared inside its scope rather
        # than spelled fully qualified. Don't match bare homonyms elsewhere.
        if not pattern.search(content) and not (path in canonical and leaf_pattern.search(content)):
            continue
        if re.match(r"\s*(?://|/\*|\*|#(?!define))", content):
            continue
        if path.startswith("tests/"):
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
        # Production definitions first, then source-adapter definitions,
        # production references, and fixture/test references.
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


def show_route(domain, *, tests_only=False, query=None):
    print(f"Domain: {domain['id']} — {domain['label']}")
    if not tests_only:
        for role, entry in iter_entries(domain):
            print(f"{ROLE_NAMES[role]}: {entry_text(entry)}")
        print("Contract: " + ", ".join(domain["contracts"]))
    print("Tests: " + ", ".join(domain["tests"]))
    if not tests_only:
        names = [name for entry in domain["owners"] for name in entry.get("symbols", [])]
        exact_entries = [entry for _, entry in iter_entries(domain) if any(
            name == query or name.split("::")[-1] == query for name in entry.get("symbols", [])
        )]
        if exact_entries or names:
            symbol = (query if exact_entries and query else names[0]).split("::")[-1]
            paths = [entry["path"] for entry in exact_entries or domain["owners"]]
            print(f"Search next: git grep -n -F -e {shlex.quote(symbol)} -- " + " ".join(map(shlex.quote, paths)))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--symbol", metavar="NAME", help="find exact symbol definitions and references")
    mode.add_argument("--tests", metavar="DOMAIN", help="show closest test suites")
    mode.add_argument("--path", metavar="PATH", help="find domains for a repository file or directory")
    mode.add_argument("--changed", metavar="REF", help="route branch and local changes since the merge base with REF")
    mode.add_argument("--list", action="store_true", help="list available domains (default)")
    mode.add_argument("--check", action="store_true", help="validate routes, generated map and source ownership")
    mode.add_argument("--write-map", action="store_true", help="regenerate docs/PROJECT_MAP.md")
    parser.add_argument("query", nargs="*", help="domain, RU/EN symptoms or registered symbol")
    parser.add_argument("--json", action="store_true", help="emit complete structured search results")
    args = parser.parse_args(argv)
    if args.query and (args.symbol or args.tests or args.path or args.changed or args.list or args.check or args.write_map):
        parser.error("choose a query or one option")
    if args.json and (args.check or args.write_map):
        parser.error("--json applies to search/list modes")
    if args.symbol and not SYMBOL.fullmatch(args.symbol):
        parser.error("--symbol expects an identifier, optionally qualified with ::")
    try:
        domains = load_registry(ROOT)
        if args.check:
            errors = check(ROOT, domains)
            if errors:
                print("\n".join(errors), file=sys.stderr)
                return 1
            print(f"Owner routes, generated map and canonical source ownership OK ({len(domains)} domains)")
            return 0
        if args.write_map:
            (ROOT / MAP).write_text(generate_map(domains), encoding="utf-8", newline="\n")
            return 0
        if args.changed:
            base, paths = changed_paths(ROOT, args.changed)
            matched, changes, unmapped = changed_routes(ROOT, domains, paths)
            if args.json:
                emit_json(matched, base=base, changes=changes, unmapped_paths=unmapped)
            else:
                print(f"Changes since merge base {base[:12]} (including local edits/new files):")
                for change in changes:
                    print(f"  {change['path']}: {', '.join(change['domains'])}")
                for path in unmapped:
                    print(f"  {path}: UNMAPPED — inspect consumers and update the registry if needed")
                if not paths:
                    print("  No changes.")
                for domain in matched:
                    print()
                    show_route(domain, tests_only=True)
                print("\nRegistry candidates only; inspect consumers before choosing validation scope.")
            return 0
        if args.path:
            matches = list(path_routes(ROOT, domains, args.path))
            if args.json:
                emit_json([domain for domain, _ in matches], path=args.path,
                          matches=[{"domain": domain["id"], "role": role, "path": path}
                                   for domain, entries in matches for role, path in entries])
            else:
                for domain, entries in matches:
                    print(f"Domain: {domain['id']} — {domain['label']}")
                    for role, path in entries:
                        print(f"  {PATH_ROLES[role]}: {path}")
            if not matches:
                print(f"No registered domain for {args.path}; try --list or --symbol.", file=sys.stderr)
                return 1
            return 0
        if args.list or not (args.query or args.symbol or args.tests):
            if args.json:
                emit_json([{"id": domain["id"], "label": domain["label"]} for domain in domains])
            else:
                for domain in domains:
                    print(f"{domain['id']:14} {domain['label']}")
            return 0
        query = args.symbol or args.tests or " ".join(args.query)
        matched = routes(domains, query, symbols_only=bool(args.symbol))
        hits = []
        if not args.tests and SYMBOL.fullmatch(query) and (
            args.symbol or not matched or routes(domains, query, symbols_only=True)
        ):
            hits = symbol_hits(ROOT, domains, query)
            if not hits and args.symbol:
                print(f"No exact production/test symbol found: {query}", file=sys.stderr)
                return 1
            if hits and not args.json:
                print("Symbol candidates (definition heuristic; tracked source, vendor excluded):")
                for definition, role, path, line, content in hits:
                    kind = "definition candidate" if definition else "reference"
                    print(f"  {kind} [{role}] {path}:{line}: {content[:140]}")
                if matched:
                    print()
        if args.json:
            emit_json(matched, query=query, symbols=[
                {"definition_candidate": definition, "role": role, "path": path,
                 "line": line, "text": content}
                for definition, role, path, line, content in hits])
            return 0 if matched or hits else 1
        for i, domain in enumerate(matched[:3]):
            if i:
                print()
            show_route(domain, tests_only=bool(args.tests), query=query)
        if len(matched) > 3:
            print("Other matching domains: " + ", ".join(d["id"] for d in matched[3:]))
        if not matched and not hits:
            print("No matching route; try a listed domain, RU/EN alias or --symbol.", file=sys.stderr)
            print("Domains: " + ", ".join(d["id"] for d in domains), file=sys.stderr)
            return 1
        return 0
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"locate: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
