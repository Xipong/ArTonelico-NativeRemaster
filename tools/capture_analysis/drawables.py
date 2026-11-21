"""Read paired probe drawables and write lossless pixel comparison evidence."""
from contextlib import contextmanager
import hashlib
import io
import json
from typing import cast
from zipfile import ZIP_DEFLATED, ZipFile

from PIL import Image, ImageChops


class Capture:
    def __init__(self, archive):
        self.archive = archive
        report = json.loads(archive.read('public-probe.json'))
        self.launcher_sha256 = report['launcher_sha256']
        self.exit_code = report['private_launch']['child_exit_code']
        self.log = archive.read('native.log').decode(errors='replace')
        self.frames = {}
        for record in report['presented_frames']:
            frame = record['source_frame']
            if frame in self.frames:
                raise ValueError(f'duplicate source frame {frame} in {archive.filename}')
            self.frames[frame] = record

    def rgb(self, frame, size, viewport):
        record = self.frames[frame]
        if tuple(record['size']) != size or tuple(record['viewport']) != viewport:
            raise ValueError(f'unmatched drawable/viewport at {frame}: {record}')
        with self.archive.open(record['file']) as member, Image.open(member) as image:
            if image.size != size:
                raise ValueError(f'actual image size {image.size} differs from {size} at {frame}')
            return image.convert('RGB')


@contextmanager
def open_pair(original, current):
    with ZipFile(original) as old_zip, ZipFile(current) as new_zip:
        old, new = Capture(old_zip), Capture(new_zip)
        if old.launcher_sha256 != new.launcher_sha256 or old.exit_code != 0 or new.exit_code != 0:
            raise ValueError('comparison requires same executable and normal game exit on both runs')
        yield old, new


def difference(original, current):
    delta = ImageChops.difference(original, current)
    box = delta.getbbox()
    extrema = cast(tuple[tuple[int, int], ...], delta.getextrema()) if box else ()
    return {'different_box': box,
            'max_channel_delta': max((high for _, high in extrema), default=0),
            'rgb_sha256': [hashlib.sha256(im.tobytes()).hexdigest() for im in (original, current)]}


def png(image, **options):
    buffer = io.BytesIO()
    image.save(buffer, 'PNG', **options)
    return buffer.getvalue()


def write_comparison(target, report, members, *, expected_count=None):
    with ZipFile(target, 'x', ZIP_DEFLATED) as output:
        output.writestr('comparison.json', json.dumps(report, indent=2) + '\n')
        for name, data in members:
            output.writestr(name, data)
    with ZipFile(target) as check:
        if check.testzip() is not None or (expected_count is not None and len(check.namelist()) != expected_count):
            raise ValueError('invalid comparison archive')
