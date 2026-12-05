from pathlib import Path
import sys

file = Path(sys.argv[1]) / 'tests/host_presentation_win32.cpp'
contents = file.read_text()
before = 'bool scheduled_picture_available(){return available;}'
if contents.count(before) != 1:
    raise RuntimeError(before)
file.write_text(contents.replace(before, 'bool prepare_scheduled_source_drawable(){return false;}\n' + before))
