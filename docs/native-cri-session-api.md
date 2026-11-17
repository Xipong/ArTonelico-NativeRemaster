# Native session API dependency boundary

`native_cri_session.hpp` declares the existing session/control API without
including the native IRX host, libsd, or native library implementation headers.
The existing `start(Image)` signature still takes the same image value. Only
its declaration needs a forward declaration; image construction and the session
implementation still require `bozo/native/compiled_libraries.h` explicitly.
The generated private image descriptor already includes that header itself.

The real lossless stream and bounded file-refill translation units now compile
against the session API without importing the native host. This is dependency
isolation, not a new player, transport, source owner, clock, or handoff. The
existing lightweight SIF callback type remains part of the API. No SIF server
registration or ownership is inferred from an API reference.

Class and method bodies, member order, lifecycle, queue acceptance and failure
semantics are unchanged. The implementation retains its full vendor dependency;
no source file or package inventory entry was added or removed. Existing source
binding receipts continue to bind the changed header and implementation bytes.

Tests hash the unchanged bodies, compare layouts against the previous dependency
form, and compile the actual stream/file-refill consumers with forbidden native
host headers. Reintroducing the transitive include must fail. The existing
private-IRX session/producer regressions qualify behavior separately; this
refactor is not a live device or game playback qualification.
