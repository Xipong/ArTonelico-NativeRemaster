# Native IPU inverse-transform import

Adapted from [ps2-native-recomp 827cc46](https://github.com/exoteric33/ps2-native-recomp/commit/827cc46f0146822826155a91e683e6799fb2a337), MIT. The existing `upstream/runtime/LICENSE` retains the donor license.

The actual IPU BDEC decoder now calls the isolated inverse transform. Its scalar
fallback preserves the old operation ordering. On x86, a function-targeted AVX2
kernel is chosen once after CPU feature detection, without changing the minimum
ISA of the executable or requiring `-march=native`. ARM and other targets use the
scalar kernel. The source has floating-point contraction explicitly disabled.

Only the inverse-transform kernel and its exactness regression are imported.
The donor's fused dequantization/parser changes are intentionally not included:
coefficient parsing, quantization, mismatch control, DMA, and output scheduling
remain unchanged. The original coefficient domain is -2048..2047; tests also
cover wider bounded values, not arbitrary unbounded integers.

Run `python -m unittest discover -s tests -p test_ipu_idct.py` for a bounded
standalone differential test and production wiring checks. The donor C++ test
accepts a random-block count and seed for longer runs. No copyrighted game data
is needed.

Verification: GCC 14 and Clang 19 portable builds each compared 1,085,684 blocks
against the former scalar kernel with zero differences; ASan/UBSan compared
105,684 blocks. Both production `idct` and `idct_plain` are checked. This is not
a full FMV playback or Steam Deck performance measurement; no frame-rate gain
is claimed without a representative playback benchmark.
