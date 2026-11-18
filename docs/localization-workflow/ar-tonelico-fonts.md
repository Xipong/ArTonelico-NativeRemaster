# Ar tonelico Japanese fonts and Cyrillic adaptation

Use when selecting or changing font artwork/metrics. Reuse an accepted project choice for ordinary text updates instead of reopening font comparison.

Measure Cyrillic advances and render glyphs before choosing a Japanese family for Russian labels: complete `cmap` coverage is not proportional spacing.

In inspected FOT-Rodin Pro B (`0987c57944b505e7bc62b51efc2102942aacb9ec735a4276e86572a8c8be5ac7`), all 66 Russian letters including Ё/ё advance1000 at UPEM1000. Tested `palt`/`pwid` leave Russian spacing unchanged while the Japanese positive control changes. Check both scripts instead of assuming shaping failed.

Adapt placement/sidebearings without horizontally squeezing outlines; compare unchanged glyph rasters at the intended size. Local font names/metadata do not prove an official variant or identify the game's original font. Compare the same original Japanese glyphs without decorative effects first: outline, gradient, shadow and shear can make different families look alike.
