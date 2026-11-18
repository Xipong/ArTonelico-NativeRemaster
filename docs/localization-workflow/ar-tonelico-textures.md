# Ar tonelico baked texture localization

Use for Japanese lettering embedded in textures or replacement-key/rendering failures, not scenario/workbook translation. Current project recipes and consumers own paths and release scope.

## Authoring and native keys

Use `tools/extract_texture_localization.py` for bounded ELF/FP/LZR inventory and `tools/build_texture_localization.py` for explicit source rectangles. Keep source imagery, recipes, proofs and DDS private. Strict package input is the clean `delivery/` child containing only `texture-localization.json` and listed `textures/<normalized-key>.dds`, not the authoring root.

Compute keys through native indexed upload/CLUT/XXH3, not resource names or an HD pack's palette-only match. For PSMT4/CSM1 CPU source-upload fixtures, upload the 16-entry RGBA32 CLUT as 8×2: 16×1 leaves the second native palette row unknown and the coherent key empty. A header-reconstructed full-level key does not prove the actual TIM2 caller, CLAMP/CLUT/mip state or per-label UV.

Header PSM may differ from runtime storage PSM. Derive T4/T4HL/T4HH or T8/T8H variants by feeding the same indices/CLUT through the production writer/hash. Normal full-level T4 hashes raw GS blocks; high-index formats hash row-index bytes. Renaming a suffix keeps the wrong digest. Count authored atlases/regions separately from physical DDS key variants.

## Replacement lifetime and GS hazards

If a correct high-index key works during fade then reverts to Japanese, inspect framebuffer hazards and shadow invalidation before changing DDS. CT24 writes low24; T8H/T4HL/T4HH occupy upper planes. Physical page overlap alone is not feedback.

Repair planner admission and validity masks together, retaining true shared-bit/unknown-write refusal and a page-level masked skip so retained high bits do not force word scans per draw. Cache texture digests by content/validity generations for the planes actually read, separately from palette/CLUT-slot hashes. Global palette churn does not change texture bytes. Collect dependency pages from real stream callbacks to preserve raw-block and current-region byte-offset contracts.

## Help-page surfaces and captures

Separate illustrations, title atlases and font text. The encounter-gauge TIM has no Japanese lettering; its heading/explanation use other consumers. Its parser yields T8, while observed sprite1037 uses T8H with CPSM16. Derive keys from actual GS format/CLUT/TEXA/UV. Bind whole registry records (`id, flags, pathptr`, stride12): a flags-field pointer is not a resource ID.

If a cold-boot localization patch forbids quick-save, retain that guard. Use an explicitly copied agent-owned card with unpatched text mode for diagnosis. A read-only snapshot of the exact owned process can bind stable help/descriptor objects to raw GS draws without a new logger; preserve PID/creation/module identity. Such a snapshot is not an exact PC-event witness, and native lookup is distinct from translated-pixel acceptance.

## DDS and PS2 alpha

Check header and raw alpha with the native parser. Pillow 12.3.0's DXT5 writer emitted a pitch-like `DDSD_LINEARSIZE` instead of the compressed base-level byte count; stock alpha encoding shifted some raw-opacity128 edges by over25. The project writer corrects LINEARSIZE and explicitly encodes bounded BC3 alpha extrema/interpolation. Do not normalize PS2 opaque128 to255 or confuse preview alpha×2 with file data.
