"""Read and verify every native drawable as the proof process presents it."""
import hashlib
import json
from pathlib import Path

from probe_portable import present_capture_info


def consume(folder, sources, keep, width, height, finished):
    pictures = folder / 'pictures'
    selected = {}
    digest = hashlib.sha256()
    raw_size = width * height * 3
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
            row = (json.dumps({'output':ordinal, **metadata}, sort_keys=True, separators=(',',':'))+'\n').encode()
            journal.write(row)
            digest.update(row)
            if ordinal in keep:
                selected[ordinal] = metadata
            else:
                path.unlink()
                directory.rmdir()
    return {'pixels':selected, 'all_output_sha256':digest.hexdigest(), 'checked_drawables':len(sources)}
