# VU0 execution

VU0 macro instructions in EE AOT already become native C++/SIMD helpers from
`ps2/vu.hpp`. They can still carry gameplay and source-time effect calculations;
replacing a whole algorithm is separate from changing its arithmetic backend.

VU0 micro mode executes the current 4 KiB instruction memory directly.
VIF0 uploads and VCALLMS share the [same execution path](../../upstream/runtime/core/runtime/src/ee/vu0_micro.inl).
The unit owns a separate 4 KiB data memory, flag and quotient timing, and
branch delay state. An MPG upload marks changed 512-byte pages for hazard
scanning. State restore invalidates the entire scan. Both operations also
invalidate the cached quotient analysis.

`PS2_VU0_LOG=1` logs code, data and register hashes at call boundaries.
Run `python -m pytest -q tests/runtime/test_vu0_runtime.py` for arithmetic,
flags, control flow, VIF upload, code replacement and restore coverage.

[Native execution boundaries](native-vu-assessment.md) describe the rendering
and effect calculations owned by the native scene and shaders.
