#!/usr/bin/env python3
"""Read-only TIM2 envelope inspection of captured workspace bytes, not game validation."""
import argparse
import json
from pathlib import Path
from at1_tim2 import inspect_tim2

MAX_FILE_PICTURES=4096
MAX_REPORT_PICTURES=8192


def inspect_bytes(data, *, picture_budget=MAX_FILE_PICTURES):
    """No IO or suffix-based format guesses; unsupported payloads remain opaque."""
    if data is None:
        return {'status':'missing'}
    if data[:4] != b'TIM2':
        return {'status':'unrecognized','format':None}
    # Bound metadata expansion before the unchanged parser allocates rows.
    if (len(data)>=8 and data[4] in (3,4) and data[5] in (0,1)
            and int.from_bytes(data[6:8],'little')>min(MAX_FILE_PICTURES,picture_budget)):
        return {'status':'inspection_budget_exceeded','format':'TIM2'}
    try:
        metadata=inspect_tim2(data)
    except ValueError as error:
        return {'status':'malformed_envelope','format':'TIM2','error':str(error)}
    return {'status':('unsupported_envelope' if metadata.get('pixel_decode')=='unsupported'
                      else 'envelope_inspected'), 'format':'TIM2','metadata':metadata}


def inspect_snapshot(snapshot):
    """Borrow one already-captured snapshot. No file reopen, decoding or writes."""
    rows=[];remaining=MAX_REPORT_PICTURES
    for entry in snapshot.entries:
        result=inspect_bytes(snapshot.get(entry['asset_id']),picture_budget=remaining)
        remaining-=len(result.get('metadata',{}).get('pictures',()))
        rows.append({**dict(entry),'inspection':result})
    return {'format':'at1-asset-workspace-inspection-v1',
            'scope':'selected bytes from one captured snapshot',
            'source_rpk_verification':'not_performed','gameplay_compatibility':'not_evaluated',
            'pixel_decode':'not_performed','writes_performed':False,'assets':rows}


def main(argv=None):
    import asset_directory as directory
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--workspace',type=Path,required=True)
    parser.add_argument('--catalog',type=Path,required=True)
    args=parser.parse_args(argv)
    try:
        snapshot=directory.DirectorySnapshot(args.workspace,directory.load_json(args.catalog))
        result=inspect_snapshot(snapshot)
    except (ValueError,OSError,KeyError,TypeError) as error:
        parser.exit(1,str(error)+'\n')
    print(json.dumps(result,indent=2))
    return 0

if __name__=='__main__':raise SystemExit(main())
