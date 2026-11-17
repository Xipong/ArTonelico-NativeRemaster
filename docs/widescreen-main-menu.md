# Source-bound main-menu horizontal composition

The main-menu row backgrounds previously stayed at original X coordinates while
ordinary cached text used the widescreen UI affine mapping. This change admits
only nine cap/fill/cap records to the existing final-XYZ transform. It is not a
blanket screen offset, font metric change, texture replacement or full-HUD fix.

## Retail source evidence

Exact JP retail SHA-256 remains the cold-boot gate. Template `0x417c30` contains
three type-25 operations using atlas bases `0x412270`, `0x4122c0`, `0x412220`,
width 190, followed by a type-15 text operation using resource `0x411100`.
The atlas resource's first word (55) is **not** the template operation type.

Main-menu row draw calls `0x119060`, then `0x1163b0` / `0x116588`. The original
jump table at `0x968110` resolves type 25 to `0x117d6c`, which creates the
horizontal three-piece descriptor and sets its stretch flag. `0x123bd8` emits
left and right caps through `0x1147e8`, and stretched middle through `0x114ccc`.
Each group uses base, base+20, base+40. All four final XYZ stores already have
widescreen hooks, but these records were absent from their allowlist.

Type 15 resolves to `0x117164`, continuing through `0x117638` to `0x13233c`.
Its cached glyph branch calls `0x131c2c` at `0x1324d8`, whose final XYZ stores
already apply the text transform. The fix applies that exact same transform to
all nine panel records. Adjacent atlas records remain unmodified.

The source menu occupies x=34..224 (inclusive bounds reach 225); in the fitted
640-coordinate widescreen UI domain those edges become 105.5..248. Text's
relative inset is scaled consistently. Y coordinates and all non-X packet bits
remain identical. Movie and invalid-frame gates remain unchanged.

## Reproduce

Set `AT1_RETAIL_ELF` to your exact retail ELF, optionally `AT1_RUNTIME_INCLUDE`
to an existing runtime include directory, and run:

```
python tests/test_widescreen_menu.py
```

The CPU-only sanitizer test verifies retail template/jump-table witnesses,
589,824 panel/text pairs over every 16-bit fixed-point X value, adjacent-resource
exclusion, eight row edges and frame/movie gates. No retail assets are committed.

This is source-level geometry verification, not a gameplay screenshot or full
menu acceptance. Other panels, cache-miss edge cases, cursor composition and
mouse hit-region activation still need their own verification. Do not enable
widescreen mouse solely on the strength of this allowlist change.
