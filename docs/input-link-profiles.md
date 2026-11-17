# Test link profiles are not receipt profiles

The first migrated consumer is `test_native_pc_mouse.py`. Its ordered twelve
translation units live in `tests/native_input_link_profiles.py`; compiler flags,
optional SDL/keymap linkage, sanitizer options, and execution stay in the runner.
No runtime policy or production build list changes.

Three contracts remain deliberately separate:

* **Receipt**: source files whose bytes identify an adapter transformation.
* **Staging**: source-to-runtime paths delivered to a build, including headers.
* **Link**: implementation translation units compiled by a particular fixture.

This fixture directly includes System and Coordinator implementation files in
`native_pc_mouse_cpu.cpp`. They must not also appear as link modules. Conversely,
input prompts is a linked dependency even though it is not an EVD receipt source.
The optional host keymap remains conditional and outside this fixed profile.

A full compiler-command parity test checks an independently frozen original list,
all SDL/sanitizer combinations, compiler tokenization, include order, output and
execution arguments. This is not a migration of the remaining direct/indirect
coordinator consumers or a claim that one universal input library can replace all
source-specific adapters.

The runner loads its exact adjacent profile by file path, preserving standalone
`python -I` and `spec_from_file_location` imports without modifying `sys.path` or
registering a global helper module. Missing/symlinked profiles fail explicitly.
