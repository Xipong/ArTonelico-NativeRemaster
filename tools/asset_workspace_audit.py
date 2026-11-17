#!/usr/bin/env python3
"""Read-only bounded audit of one pinned editable asset-directory snapshot."""
import argparse
import json
from pathlib import Path
import asset_directory as directory


def audit(workspace,source_catalog):
    snapshot=directory.DirectorySnapshot(workspace,source_catalog)
    entries=[dict(row) for row in snapshot.entries]
    return {'format':'at1-asset-workspace-audit-v1',
            'source_rpk_verification':'not_performed','gameplay_compatibility':'not_evaluated',
            'scope':'one captured snapshot; selected identities only',
            'writes_performed':False,'selected':len(entries),
            'captured':sum(row['present'] for row in entries),
            'missing':sum(not row['present'] for row in entries),
            'digest_changed':sum(row['digest_changed'] is True for row in entries),
            'digest_unchanged':sum(row['digest_changed'] is False for row in entries),
            'assets':entries}


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--workspace',type=Path,required=True)
    parser.add_argument('--catalog',type=Path,required=True,help='caller-trusted original source catalog')
    args=parser.parse_args(argv)
    try:result=audit(args.workspace,directory.load_json(args.catalog))
    except (ValueError,OSError,KeyError,TypeError) as error:parser.exit(1,str(error)+'\n')
    print(json.dumps(result,indent=2))
    return 0

if __name__=='__main__':raise SystemExit(main())
