# Frame-qualified draw evidence

Grathnode now uses the existing native DrawEvidenceBuffer with an adapter-local SourceDrawFrame marker containing its original stack and begin-frame token. The marker is opaque to the reusable component; source callbacks and stack offsets stay in the adapter. No new generic lifecycle API is introduced.

Its close policy intentionally differs from Title: revocation clears only the candidate. Previously collected evidence and its token remain until the existing collection cleanup. The marker also survives candidate cleanup. No call to the buffer revoke operation is used by this adapter. Begin-frame comparison remains distinct from collected-frame acceptance, including wrap/boundary values.

All source predicates, draw begin/end order, generation, submitted ACK and frame-boundary cleanup remain unchanged. Gallery image/overlay state is not altered or folded into this checkpoint.

The differential test adds 137,257 composite-marker state observations against the original field assignments, including independent candidate/collection clearing and 32/64-bit boundary values. The existing actual-source coordinator regression remains required. This is behavior-preserving storage decomposition, not new input support.
