# Explicit TIM2 edit and rebuild

`tools/edit_native_resources.py` takes a baseline AT1RES blob, its full indexed
producer receipt, the reviewed resource profile, and explicit `--replace
ORDINAL=FILE.tm2` selections. It writes a fresh output directory containing
`fonts.at1res`, `native-resource-package.json`, and `at1_resource_manifest.hpp`.
It never modifies the baseline, supplied replacements, current checkout or an
existing destination. Publication uses the Linux/WSL no-overwrite directory
publisher. Windows publication is not implemented or tested.

The baseline's full size/digest, header, every index row and decoded payload are
checked against its receipt before replacement. An old aggregate receipt without
indexed assets must be regenerated through the existing original producer first.
Replacements must name existing ordinals exactly once. The existing TIM2 envelope
and memory bounds apply; valid new sizes are permitted. Offsets, decoded hashes,
whole-blob hash and generated compiled binding are recomputed together. There is
no pixel conversion, palette rewrite, dimension policy or inferred GPU identity.
A structurally valid texture need not be visually suitable for its original use.

The edited receipt has a distinct format and mandatory history. Original source
coordinates, asset IDs, compressed sizes and hashes identify the original
ancestor, not a claim that its compressed bytes decode to the edited texture.
The immediate baseline blob/receipt digests and each changed ordinal's old/new
size and digest record the explicit edit. A previously edited baseline can be
edited again; retain its receipt separately to preserve the history chain. These
hashes establish consistency, not authorship, signatures or trust in arbitrary
inputs. Existing original producer receipts retain their original meaning.

Output is not activated automatically. Review the receipt and payload, explicitly
select the new receipt and header in a copied build tree through the existing
resource manifest workflow, and rebuild. The runtime still admits only the
compiled package size/digest and ELF/source binding. Merely changing a disk
payload or JSON hash does not change that authority. The admitted package can be
split with `resource_directory.py` for the existing cold-boot directory consumer.
There is no hot reload or broader resource loader; the current default consumer
is the font TIM2 package, and existing original fallback is unchanged.

Current edited SOURCE/PLAYER records identify the edit producer rather than
mislabeling it as the original decoder. Their dependency inventories must include
the edit tool and its secure filesystem helper. Original formats preserve their
prior inventories. The binary AT1RES format and runtime class/allocator ABI do not
change. CPU Session tests supply allocator completion, not a live game or GPU.

## Edit a split directory directly

After splitting the reviewed baseline with `resource_directory.py`, edit its
fixed ordinal files, for example `00000001.bin`. These are raw TIM2 containers,
not PNG images; the baseline receipt maps ordinals to their original names. Then
run the same edit producer with `--from-directory EDITABLE_DIRECTORY` instead of
`--replace ORDINAL=FILE.tm2`. The baseline `--blob`, full `--receipt`, `--profile`
and fresh `--output` remain required. The two selection options are exclusive.

The directory index must remain byte-identical to the reviewed baseline index.
Do not update that index manually after resizing a payload: the rebind producer
recomputes offsets and hashes in its new output. Every expected ordinal file must
be present, regular and satisfy the same TIM2/memory bounds. Changed payloads
are detected by exact bytes, including valid size changes. No changes, missing
files, corrupt payloads, observed symlinks or index drift fail before publication.
Extra filenames are ignored without opening, matching the runtime reader; edits
to unrelated filenames are not selected. The receipt records precisely which
known ordinals changed and their before/after sizes and digests.

One no-follow directory capability owns the traversal. Renaming/replacing its
path cannot redirect later reads to a different directory, and captured payload
bytes are owned before rebinding. This is not an atomic multi-file snapshot:
finish editing first. Concurrent changes can produce a mixed captured version,
whose exact bytes and hashes will be recorded; no consistency beyond the stated
validation is promised. The editable directory and trusted baseline are never
modified, and publication still refuses an existing output. Linux/WSL and
compiled-admission/rebuild limitations above remain unchanged.

## Bootstrap the shipped default baseline

The shipped font blob normally has only an aggregate default binding, not an
indexed edit receipt. Use the edit tool's separate recovery mode:

```
python tools/edit_native_resources.py --blob fonts.at1res \
  --profile config/native-resource-profile.json --recover-default-elf boot.elf \
  --output recovered-baseline
```

This accepts only the independently pinned reviewed profile, its exact default
font blob and its exact ELF. A supplied changed profile cannot redefine those
pins. It checks the existing loader/ELF binding, reads the actual root/member FP
descriptors, compares each source ordinal/name/sector/size with the authenticated
blob, and validates all index padding, extents, payload hashes and TIM2 envelopes.
No RPK is opened and no compressed member is decompressed. Compressed hashes are
inherited from the pinned blob, not newly measured against an RPK.

The new directory contains only `recovered-baseline.json`, with a distinct
baseline-only format and explicit recovery evidence. Pass that file as `--receipt`
to the existing edit workflow, including `--from-directory`. Do not select it as
`config/native-resource-package.json`: direct build/header/PLAYER selection of
this wrapper is unsupported and rejected. Editing produces the already supported
edited receipt and reviewed generated header. Its baseline receipt digest covers
the complete recovered wrapper; retain it to preserve that history link.

Recovery is deliberately not a general package importer and cannot bootstrap an
arbitrary selected, modified or merely rehashed package. The evidence records
content consistency, not authorship or a signed audit trail. All inputs remain
unchanged, output must be new, and the same Linux/WSL publication and non-atomic
input-capture limitations apply. Tests use private exact defaults read-only;
no original asset bytes are included in the test sources or published changes.
