# Original enclosing owner reset and HSE history

The private-input `tests/test_native_hse_owner_lifecycle.py` extends the original object wrapper witness with the actual `0x1DA948` reset. Its leaf initializers at `0x138348`, `0x1EBEE4` and `0x1EBF34` are extracted from pinned source too, not replaced by successful no-op stubs. The owner reset clears alternate resource and transform pointers, initializes twenty callback slots, and calls `0x125D38`, which calls the original HSE reset `0x125C00`.

The existing fixture observes successful `0x125C00` returns to advance its actor generation. The test now demonstrates that an actual enclosing owner reset reaches this boundary exactly once, including on reuse of the same owner address. It preserves the original specialized HSE mode/flag set by `0x125D38`, binds the real B01 data again and runs the actual enclosing draw wrapper. Complete emitted streams remain identical to the prior three-position oracle.

After an owned pair has accepted two frames and produced its middle sample, the same owner is reset again. A frame with the same address and retained packet bytes but the new observed reset generation must retire the pair. Sampling then refuses without replacing caller output. This is a real source-reset-to-existing-pair invalidation witness, not an invented generation based on address alone.

This is still an isolated execution boundary: generation observation is fixture-local. It does not establish every destructor, pooling path, resource reload, camera change or scene submission owner. In particular, the optional +256 record is not promoted to a camera identity, and live interpolation stays disabled. No original data, generated source, screenshots or saves are published or modified.
