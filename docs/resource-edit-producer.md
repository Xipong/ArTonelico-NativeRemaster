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
