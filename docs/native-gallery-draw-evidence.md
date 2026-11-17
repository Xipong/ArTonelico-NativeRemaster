# Gallery draw-evidence storage

Gallery uses a separate DrawEvidenceBuffer with the existing adapter-local SourceDrawFrame marker. Stack and begin-frame token remain explicit and are still compared at every original image/overlay/end seam.

This change moves only candidate, collected value, collected token and stack/begin-frame storage. Draw context, image-entered/image-complete/overlay-complete flags remain in the source adapter. Their source predicates and exact clearing order are untouched. Revocation clears only the candidate and the pre-existing image flags; it deliberately does not clear collected evidence or the marker. Collection cleanup remains at its old boundaries.

A mechanical reverse substitution of the complete coordinator implementation is byte-identical to its parent. The existing 137,257 composite-marker differential cases remain, with additional two-instance checks proving that candidate or collection cleanup cannot affect the other owner. Actual Gallery source-handler/hidden-overlay/ACK regressions are still required. No new input or renderer behavior is added.
