# Native text flow boundary

`at1::text_flow::plan` accepts immutable encoded text, contiguous measured token
spans and a fixed-point line width. It produces an owned byte stream, native
line count and glyph offsets/advances. It has no CPU, guest-memory, font or
renderer dependency. A failed plan leaves the caller's result unchanged.

The existing story and copied-UI consumer in `at1_text_overlay.cpp` now uses this
boundary. Its source adapter still authenticates geometry and image descriptors,
decodes the game control grammar and obtains font metrics. Guest heap allocation,
source lifetimes, typewriter timing and draw publication remain with their
existing owners. Extensions can build measured tokens without inheriting those
hardware dependencies; passing the planner does not authorize guest writes.

The planner retains every input byte and inserts only whole `CR` control tokens.
It enforces 20 lines, 255 ordinary operations, 254 columns per line and 4096 bytes
including the terminator. Pixel width and column counts are separate constraints.
The actual consumer additionally checks its native height and reparses the final
stream before publishing it.

Words that fit keep their existing metrics and wrapping. A word or unspaced
Japanese run wider than the available row now breaks at complete measured
tokens. Source closing punctuation stays with the preceding glyph; opening
brackets stay with the following glyph. Compound `CS30` remains indivisible.
The same glue rules apply across ordinary blanks and zero-width controls at
preferred word breaks; only authored `CR` overrides them explicitly.
An ink-free trailing blank may receive zero visual advance when its advance
alone exceeds the right edge. Its encoded bytes, metric offset and ordinary
operation are retained, so this does not delete text or typewriter positions.
An indivisible token group wider than the row still refuses before publication.

`tests/test_native_text_flow.py` checks exact word/control order, metric offsets,
atomic refusal and the real dialogue adapter using controlled RAM and metrics.
It does not claim a game playthrough or GPU/font visual acceptance.

## Unicode intake

`at1::utf8::next` returns one Unicode scalar and its exact byte length, without
allocations. It rejects overlong encodings, surrogates, truncated sequences and
values beyond U+10FFFF. Invalid input consumes one byte so neighbouring valid
text is not lost. `decode` adds an explicit scalar limit and commits its output
only on complete success; `sanitize` is an explicit diagnostic/UI policy.

Native texture-label intake uses the strict decoder with its existing 120-scalar
limit. Its separate ASCII/Russian font and newline grammar checks still apply.
Accepting valid Japanese or supplementary Unicode in the decoder does not claim
that these glyphs exist in the caption font. `tests/test_native_utf8.py` exercises
the shared decoder and that actual catalog consumer.

The PC quick menu uses those same scalar boundaries for drawing, measurement
and ellipsis fitting. It substitutes malformed diagnostic bytes before fitting,
preserving adjacent ASCII/Cyrillic instead of consuming them as continuations.
Widths below one tile produce an empty label, and truncation cannot split a
multibyte character. The decoder tests also exercise the real controls page in
its English fallback and configured Russian font modes.
