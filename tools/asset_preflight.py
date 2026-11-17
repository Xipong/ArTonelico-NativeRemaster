#!/usr/bin/env python3
"""Read-only catalog selection report. Does not verify/read source payload bytes."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import asset_directory as directory

MAX_CATALOG_ENTRIES = 65536


def selection_report(catalog, *, asset_ids=(), prefixes=()):
    """Metadata-only plan; it is NOT an import receipt or source authority.

    Select IDs or logical-name prefixes explicitly. Paths are reported, never
    opened. Complete importer source/encoded/decoded verification still applies.
    """
    if not isinstance(catalog,dict) or catalog.get('format')!='at1-asset-registry-v1' or catalog.get('schema_version')!=1:
        raise ValueError('unsupported asset catalog')
    binding=catalog.get('source_binding')
    if not isinstance(binding,dict): raise ValueError('invalid source binding')
    directory.sha(binding.get('rpk_sha256'))
    entries=catalog.get('assets')
    if not isinstance(entries,list) or len(entries)>MAX_CATALOG_ENTRIES:
        raise ValueError('invalid catalog assets')
    if bool(asset_ids)==bool(prefixes): raise ValueError('choose explicit asset IDs OR logical-name prefixes')
    if len(asset_ids)>directory.MAX_ENTRIES or len(prefixes)>64:
        raise ValueError('selection exceeds bounds')
    if len(set(asset_ids))!=len(asset_ids) or len(set(prefixes))!=len(prefixes):
        raise ValueError('duplicate selection')
    for key in asset_ids:
        if not isinstance(key,str) or not key.startswith('at1:'):raise ValueError('invalid asset ID')
        directory.sha(key[4:])
    for prefix in prefixes:
        if not isinstance(prefix,str) or not prefix or len(prefix)>1024 or any(ord(c)<32 or ord(c)==127 for c in prefix):
            raise ValueError('invalid logical-name prefix')
    known={}
    for entry in entries:
        if not isinstance(entry,dict) or not isinstance(entry.get('asset_id'),str):raise ValueError('invalid catalog asset')
        key=entry['asset_id']
        if key in known:raise ValueError('ambiguous source catalog')
        known[key]=entry
    if any(key not in known for key in asset_ids):raise ValueError('missing selected asset')
    chosen=[row for row in entries if (row['asset_id'] in asset_ids if asset_ids else
            isinstance(row.get('logical_name'),str) and any(row['logical_name'].startswith(p) for p in prefixes))]
    if not chosen or len(chosen)>directory.MAX_ENTRIES:raise ValueError('empty/oversized selection')
    reports=[];eligible=[]
    for original in chosen:
        report={'asset_id':original['asset_id'],'logical_name':original.get('logical_name'),
                'status':'rejected','reason':None}
        try:
            decoded=original['decoded'];info=original['source']
            if original.get('kind')=='container' or decoded.get('codec') not in {'identity','LZR'}:
                raise ValueError('only non-container identity/LZR assets supported')
            name=original['archive_path'] or original['original_path']
            logical=name[:-4] if decoded['codec']=='LZR' else name
            row=dict(asset_id=original['asset_id'],container_path=original['container_path'],name=name,
                     offset=info['byte_offset'],size=info['size'],original_sha256=info['sha256'],
                     codec=decoded['codec'],decoded_size=decoded['size'],decoded_sha256=decoded['sha256'],
                     file='/'.join(['assets',*original['container_path'][1:],logical]))
            # MAX_SOURCE is an absolute policy ceiling, not a measured RPK size.
            directory.validate_rows([row],directory.MAX_SOURCE)
            eligible.append(row)
            report.update(status='metadata_eligible',file=row['file'],codec=row['codec'],
                          encoded_bytes=row['size'],decoded_bytes=row['decoded_size'])
        except (ValueError,KeyError,TypeError,AttributeError) as error:
            report['reason']=str(error)
        reports.append(report)
    conflicts=[]
    if eligible:
        try:directory.validate_rows(eligible,directory.MAX_SOURCE)
        except ValueError as error:conflicts.append(str(error))
    total=sum(row['decoded_size'] for row in eligible)
    return {'format':'at1-asset-preflight-v1','source_verification':'not_performed',
            'writes_performed':False,'payloads_read':False,'selected':len(chosen),
            'metadata_eligible':len(eligible),'rejected':len(chosen)-len(eligible),
            'selection_conflicts':conflicts,'metadata_selection_valid':len(eligible)==len(chosen) and not conflicts,
            'decoded_bytes':total,
            'fits_directory_snapshot_budget':total<=directory.MAX_SNAPSHOT,
            'assets':reports}


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--catalog',type=Path,required=True)
    selector=parser.add_mutually_exclusive_group(required=True)
    selector.add_argument('--asset-id',action='append',default=[])
    selector.add_argument('--prefix',action='append',default=[],help='case-sensitive logical-name prefix; repeatable')
    args=parser.parse_args(argv)
    try:report=selection_report(directory.load_json(args.catalog),asset_ids=args.asset_id,prefixes=args.prefix)
    except (ValueError,OSError,KeyError,TypeError) as error:parser.exit(1,str(error)+'\n')
    print(json.dumps(report,indent=2))
    return 0

if __name__=='__main__':raise SystemExit(main())
