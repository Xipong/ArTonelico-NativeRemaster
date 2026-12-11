"""Read and verify every native drawable as the proof process presents it."""
import hashlib
import json
from pathlib import Path

from probe_portable import present_capture_info


def consume(folder, sources, keep, width, height, finished, *, reference=None):
    pictures = folder / 'pictures'
    selected = {}
    first_difference = None
    digest = hashlib.sha256()
    raw_size = width * height * 3
    if reference is not None and (len(reference) != len(sources) or
            any(row.get('output') != ordinal or row.get('source_frame') != source
                for ordinal, (row, source) in enumerate(zip(reference, sources), 1))):
        raise ValueError('Reference drawable journal differs from the replay output/source plan')
    with (folder / 'display-hashes.jsonl').open('xb') as journal:
        for ordinal, source in enumerate(sources, 1):
            directory = pictures / str(ordinal)
            path = directory / f'present_{source:05d}.ppm'
            while True:
                try:
                    if path.stat().st_size >= raw_size:
                        metadata = present_capture_info(path, source)
                        break
                except (FileNotFoundError, ValueError):
                    # A concurrent PPM write may have published just its header.
                    pass
                if finished.wait(.015):
                    # The writer has exited. Reject a missing or partial final file.
                    metadata = present_capture_info(path, source)
                    break
            if metadata['size'] != [width, height]:
                raise ValueError(f'Unexpected drawable size at output {ordinal}')
            with path.open('rb') as image:
                for _ in range(4):
                    image.readline(256)
                metadata['rgb_sha256'] = hashlib.file_digest(image,'sha256').hexdigest()
            observed = {'output':ordinal, **metadata}
            row = (json.dumps(observed, sort_keys=True, separators=(',',':'))+'\n').encode()
            journal.write(row)
            digest.update(row)
            retain_difference = reference is not None and first_difference is None and observed != reference[ordinal-1]
            if retain_difference:
                first_difference = {'output':ordinal, 'source_frame':source,
                                    'expected':reference[ordinal-1], 'actual':observed,
                                    'drawable':str(path.relative_to(folder))}
                with (folder / 'first-output-difference.json').open('x') as mismatch:
                    json.dump(first_difference, mismatch, indent=2, sort_keys=True)
                    mismatch.write('\n')
            if ordinal in keep or retain_difference:
                selected[ordinal] = metadata
            else:
                path.unlink()
                directory.rmdir()
    return {'pixels':selected, 'all_output_sha256':digest.hexdigest(), 'checked_drawables':len(sources),
            'first_output_difference':first_difference}
