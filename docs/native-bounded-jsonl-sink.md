# Native bounded diagnostic sink

The existing UI art diagnostic's file writer is now `at1::diagnostics::BoundedJsonlSink`. This is a behavior-preserving decomposition, not a new diagnostic or gameplay feature.

The component has standard C++ dependencies only. It accepts an output path, decimal frame interval, diagnostic label, record limit, and lazy header/row producers. It knows no guest addresses, CPU state, RAM, asset IDs or image ownership. Frame values are opaque counters. The existing art adapter still chooses its environment variables, EE-clock domain, exact JSON header, 4096-record cap and source-specific row serialization.

Exclusive `wbx` creation, buffering, inclusive interval, first-write header, record numbering, one-shot close, end footer, errors and process/session completion remain unchanged. Existing output is never replaced. Row producers run only after the frame gate and successful output creation. The destructor remains a fallback; the existing explicit session-end hook remains necessary for host `_Exit`.

`test_ui_trace_sink_components.py` runs an ASan/UBSan differential fixture against the frozen original Writer. It compares exact file bytes, file presence and lazy callback counts for malformed/missing intervals, boundaries, repeated frames, 4096-record saturation, exclusive-create refusal, injected short writes, explicit close, destruction and disabled paths. The test linker wraps only `fwrite` for the error case. Production I/O calls are not wrapped. Runtime staging and receipt inventory contain the mirrored header.

The coordinator's source row encoder and all ownership/input methods are unchanged. This extraction does not validate rendered art or turn diagnostic candidate packets into a presentation certificate.
