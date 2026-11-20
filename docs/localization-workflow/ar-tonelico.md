# Ar tonelico I: Japanese → Russian authoring

Use current project documentation and the accepted translation baseline. Within the checkout, `localization/RU_OPENING.md`, `localization/WORKBOOK.md`, `docs/localization-research.md` and `docs/native-russian-adapter.md` own evolving paths, commands and consumers.

## Translation surfaces

- **EVD scenario workbook:** `tools/translation_workbook.py`. Only B (Russian) and C (notes) on «Перевод» are editable. IDs include a record plus `#text/<segment-index>`; indices include opaque segments. Import requires the exact `retail-catalog.json`, checks fixed cells/sheets and invokes `compile_overlay`. Do not add UI/graph sheets or edit the fixed instruction sheet. Continue the populated workbook rather than exporting blank over accepted translations.
- **ELF UI:** separate from the scenario catalog. Its workbook/catalog binds exact ELF SHA-256, file offset, original NUL-inclusive CP932 C-string bytes/text and Russian target. File offsets are not EE virtual addresses. Preserve duplicate strings at distinct identities and real `%s`/CR/IMxx/SPxx controls. A dialogue substring is not automatically an addressable menu label.

To edit existing packaged ELF labels without the private UI workbook, use the [Nemo edit and pack recipe](../../localization/RU_OPENING.md#правка-двух-elf-подписей-немо-без-книги-и-перерисовки). It emits one replacement `AT1UI01` against the exact base package and retail ELF; it does not replace the bitmap map labels.

Use the documented compiler/render route: Unicode `compiled.json` is not runtime `.at1ru`, and menu/name/choice/dialogue consumers differ. Preserve EVD protected ASCII runs—commands, Hymmnos and ordinary ASCII—from the typed source catalog, not reconstructed translator text. Japanese byte length is not a target length limit. For a new or failing native consumer, use the specialist branch below rather than retracing all native paths for each workbook edit.

## Source and narrative identity

Japanese retail and the English prototype can both identify as `SLPS_256.04`; bind the full ELF/RPK/index, not serial or raw ordinals. Japanese retail supplies meaning; English and fan wikis provide context.

The inspected Japanese corpus contains incompatible prologues in Event/1 versus Event/3 and incompatible Jack introductions/motivations in Event/14–29 versus Event/30–42. Event/29 and Event/42 are campsite variants. Event/50's tail contains conditional battle tutorials after the aftermath in file order. Preserve/translate all identities; numbering alone proves neither execution chronology nor unused status. Generic speaker hint55 is not a global character identity.

When story graphs are requested, distinguish calendar events from later dreams/memories, variants from repeated events, character hypotheses from facts and wiki knowledge from stage-local character knowledge. Attach source IDs/hashes/quotes and time-bound relationships. The Nemo endpoint is the A.B.R. attack, battle/tutorials and immediate aftermath, not a boss inferred from an earlier numeric resource ID.

Maintain the project glossary/voices. Preserve source recipe/material/code disagreements unless the real recipe/VM consumer resolves them; consistency is not permission to repair the script silently. Durable wiki-derived graphs need full revisions with URL, revision and body hash, not truncated extraction.

## Specialist branches

| Change or symptom | Read |
|---|---|
| ELF text aliases, native controls, System widgets, boot wiring or large-source hashing | [Native text consumers](ar-tonelico-native-text.md) |
| Baked labels, GS/CLUT keys, DDS alpha or texture capture | [Texture localization](ar-tonelico-textures.md) |
| Japanese font identification or Cyrillic spacing/artwork | [Fonts](ar-tonelico-fonts.md) |

Input, AOT and renderer changes follow the corresponding native implementation documents and `PROJECT_DIRECTION.md`; they are separate from translation authoring.
