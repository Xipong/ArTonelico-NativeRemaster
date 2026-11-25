"""No game data: a two-layer disc whose second layer gives its root directory the size 0 in the volume descriptor.

Some DVD-9 images do that and keep the true size only in the root's own "." record (public pull request 48). Writes
made-up two-layer images with scripts/mkiso.py (layer 1 is a second mkiso image, its sectors 16 and up, laid behind layer 0)
and checks that the offline importer finds the files of layer 1. Bad variants
must not crash or produce invalid entries. Run: python tests/disc_layer1_cases.py.
"""
import contextlib
import io
import os
import struct
import sys
import tempfile

SECTOR = 2048
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
failed = 0
checks = 0


def check(ok, message):
    global failed, checks
    checks += 1
    if not ok:
        failed += 1
        print('FAIL: ' + message, file=sys.stderr)


def two_layers(work, pvd_root_size=0, patch=None, keep1=None):
    """Layer 0: SYSTEM.CNF, B0.ELF, L0A.BIN. Layer 1: SYSTEM.CNF, B1.ELF, L1A.BIN, L1B.BIN (4 layer-1 files).
    patch(layer1_bytes) may damage layer 1 (its sector 20 is the root directory); keep1 keeps only that many sectors of layer 1."""
    import mkiso
    names = {}
    for name, data in (('B0.ELF', b'\x7fELF' + bytes(60)), ('L0A.BIN', b'a' * 100), ('B1.ELF', b'\x7fELF' + bytes(60)),
                       ('L1A.BIN', b'b' * 5000), ('L1B.BIN', b'c' * 10)):
        names[name] = os.path.join(work, name)
        with open(names[name], 'wb') as f:
            f.write(data)
    one = mkiso.build(names['B0.ELF'], [names['L0A.BIN']])
    two = bytearray(mkiso.build(names['B1.ELF'], [names['L1A.BIN'], names['L1B.BIN']]))
    struct.pack_into('<I', two, 16 * SECTOR + 166, pvd_root_size)  # the volume descriptor's root size ...
    struct.pack_into('>I', two, 16 * SECTOR + 170, pvd_root_size)  # ... both byte orders; the "." record in sector 20 keeps 2048
    if patch:
        patch(two)
    image = bytes(one) + bytes(two[16 * SECTOR:])  # layer 1 starts with its own volume descriptor right behind layer 0
    if keep1:
        image = bytes(one) + bytes(two[16 * SECTOR:(16 + keep1) * SECTOR])
    path = os.path.join(work, 'two.iso')
    with open(path, 'wb') as f:
        f.write(image)
    return path


def py_files(path):
    import disc
    err = io.StringIO()
    try:
        with contextlib.redirect_stderr(err):
            files = [(p, l.index) for p, l, _, _ in disc.Image(path).files()]
    except SystemExit as e:
        return None, 'exit: %s' % e
    return files, err.getvalue()


def main():
    sys.path.insert(0, os.path.join(ROOT, 'scripts'))
    def damage_dot_extent(img):
        struct.pack_into('<I', img, 20 * SECTOR + 2, 21)
        struct.pack_into('>I', img, 20 * SECTOR + 6, 21)

    def short_first(img):
        img[20 * SECTOR] = 20

    def huge_size(img):
        struct.pack_into('<I', img, 20 * SECTOR + 10, 0xFFFFFFFF)
        struct.pack_into('>I', img, 20 * SECTOR + 14, 0xFFFFFFFF)

    def root_far_away(img):
        struct.pack_into('<I', img, 16 * SECTOR + 158, 0x7FFFFF00)
        struct.pack_into('>I', img, 16 * SECTOR + 162, 0x7FFFFF00)

    cases = [
        ('size 0 in the volume descriptor', {}, True),
        ('size 10 in the volume descriptor', dict(pvd_root_size=10), True),
        ('true size in the volume descriptor (nothing changed)', dict(pvd_root_size=SECTOR), True),
        ('"." record points elsewhere', dict(patch=damage_dot_extent), False),
        ('first record too short', dict(patch=short_first), False),
        ('huge size in the "." record', dict(patch=huge_size), False),
        ('root sector past the end of the image', dict(patch=root_far_away), False),
        ('root sector cut off the image', dict(keep1=1), False),
    ]
    with tempfile.TemporaryDirectory(prefix='disc-layer1-') as work:
        for label, kwargs, want_l1 in cases:
            path = two_layers(work, **kwargs)
            files, info = py_files(path)
            if want_l1 or label != 'root sector cut off the image':
                check(files is not None, '%s: disc.py stops (%s)' % (label, info))
            if files is not None:
                l0 = sorted(p for p, i in files if i == 0)
                l1 = sorted(p for p, i in files if i == 1)
                check(l0 == ['B0.ELF', 'L0A.BIN', 'SYSTEM.CNF'], '%s: layer 0 files are as before, got %s' % (label, l0))
                if want_l1:
                    check(l1 == ['B1.ELF', 'L1A.BIN', 'L1B.BIN', 'SYSTEM.CNF'], '%s: disc.py finds layer 1 files, got %s' % (label, l1))
                else:
                    check(l1 == [], '%s: disc.py finds no layer 1 files, got %s' % (label, l1))
    print('disc layer 1 cases: %d failed' % failed)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
