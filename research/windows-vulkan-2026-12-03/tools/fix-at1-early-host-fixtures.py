from pathlib import Path
import sys

root = Path(sys.argv[1])
replacements = {
    'tests/source_turn_cpu.cpp': [
        ('void suspend_presentation(){assert(false);}',
         'bool prepare_scheduled_source_drawable(){return false;}\nvoid suspend_presentation(){assert(false);}'),
    ],
    'tests/test_host_presentation.py': [
        ('namespace ps2::renderer::gpu {\nbool scheduled_picture_available(){return available;}',
         'namespace ps2::renderer::gpu {\nbool prepare_scheduled_source_drawable(){return false;}\n'
         'bool scheduled_picture_available(){return available;}'),
        ('void suspend_presentation(){assert(false);}\nbool scheduled_picture_available(){return available;}',
         'void suspend_presentation(){assert(false);}\nbool prepare_scheduled_source_drawable(){return false;}\n'
         'bool scheduled_picture_available(){return available;}'),
    ],
}
for path, entries in replacements.items():
    path = root / path
    contents = path.read_text()
    for before, after in entries:
        if contents.count(before) != 1:
            raise RuntimeError(f'{path}: {before!r}')
        contents = contents.replace(before, after)
    path.write_text(contents)
