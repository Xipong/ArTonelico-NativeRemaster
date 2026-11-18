# Native ADX codec boundary

`at1_audio_codec.hpp` contains the existing ADX header/seed and 32-sample block
mathematics in `at1::audio::adx`. It compiles using only the C++20 standard library.
Fixed-extent input spans and signed-16 coefficient/history fields express the
already validated domain. The result owns PCM, predictor history and clipping
metadata. It has no CPU, RAM, device, queue, tracing or instruction-budget access.

`at1_audio_adx.inc` remains the PS2 adapter. It validates source instructions,
pointers, formats, aliasing and scheduler budget; commits PCM and seed; restores
all scratch registers and multiply pipelines; and charges the original mono or
stereo instruction costs from the clipping count. Rejection/fallback, hooks,
block transitions, and transport ownership are unchanged. Pair-level fallback
kernels remain in that adapter. This is not a new decoder format or audio mode.

The header-only codec does not add a runtime translation unit. Runtime mirrors,
producer bindings and package/source inventories include its dependency. Old
self-contained archives do not acquire it; retained code/provenance still requires
it when metadata is incomplete.

Focused tests: `AT1_AUDIO_CODEC_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 python -m
pytest -q tests/test_audio_codec_boundary.py tests/test_audio_codec_delivery.py`.
These cover 8,192 codec/header comparisons against the frozen previous math,
an independent signed-nibble vector, and 200 mono/stereo adapter comparisons of
full CPU state and 32 MiB RAM, including rejection cases. No original assets,
Windows build, listening test or live game run is implied. Leak detection is
disabled for ptrace-restricted runners; address/undefined-behavior checks remain.
