# Shared evidence storage across UI adapters

Extra, Music Hall, Movie Theater and Save/Load now reuse the same native `DrawEvidenceBuffer` component already used by Title. This changes storage and reset calls, not source admission, drawing, navigation or presentation semantics.

Each owner has a distinct buffer instance. Source stack/return/phase checks remain in its existing observer. Successful completion stores the same binding and collection token; submission compares the same completed value, token and freshly observed binding before ACK can grant input. A buffer does not know which screen owns it and cannot accept an action.

Extra/Music/Movie retain their previous opaque stack marker on revoke and candidate clear. Save/Load never had a separate draw marker; its existing loop-stack checks remain outside the buffer and a fixed zero byte is used as an uninterpreted, unread marker. No stack proof is inferred from that byte.

The shared component tests still compare 299,593 legacy state observations. Additional multi-instance checks ensure revoking any one of four owners leaves the other owners' candidate, collected value, marker and token unchanged; markerless Save-like collection is also covered. Existing actual-source shared tests cover the owner/child/ACK paths. No new module, staging inventory, translation unit or input feature is added.
