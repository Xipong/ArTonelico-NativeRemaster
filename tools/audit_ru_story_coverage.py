#!/usr/bin/env python3
"""Compare every pinned retail EVD part with the effective Russian story pack.

Reports source IDs only. Commands, intentional opaque code and texture art are
not text, and a clean result does not certify translation quality or live UI.
"""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import re

import artonelico_resources as resources
from export_native_text_edits import story_records
from index_story_corpus import decoded_target

JAPANESE = re.compile(r"[\u3041-\u30ff\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff\uff66-\uff9f]")


def audit(catalog, package):
    targets = {row.id: decoded_target(row.translated)["text"] for row in story_records(package)}
    source = {row["id"]: row for row in catalog["records"]}
    missing = []
    kinds = Counter()
    for key, row in source.items():
        japanese = any(
            part["kind"] == "text" and JAPANESE.search(part["text"])
            for part in row["segments"]
        )
        if japanese:
            kinds[row["kind"]] += 1
            if key not in targets:
                missing.append(key)
    return {
        "source_rows": len(source),
        "source_rows_with_japanese_script": dict(sorted(kinds.items())),
        "package_rows": len(targets),
        "not_in_source_catalog": len(targets.keys() - source.keys()),
        "untranslated_source_ids": sorted(missing),
        "package_ids_with_japanese_script": sorted(
            key for key, text in targets.items() if JAPANESE.search(text)
        ),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--source", type=Path, help="Extracted Japanese retail ELF and RPK")
    source.add_argument("--installed-game-data", type=Path, help="Verified installed retail layout")
    parser.add_argument("--story", type=Path, required=True, help="Effective AT1RU04 story package")
    args = parser.parse_args()
    try:
        retail = (
            resources.Source(args.source) if args.source
            else resources.InstalledSource(args.installed_game_data.absolute())
        )
        print(json.dumps(audit(retail.catalog(), args.story.read_bytes()), indent=2))
    except (OSError, ValueError, UnicodeError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
