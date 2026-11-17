# Portable SIMD finite guard

The tile-span builder used Clang's `__builtin_elementwise_abs` to reject non-finite
triangle coefficients. GCC does not provide that builtin, preventing compilation
of this production translation unit. Replace `abs(x) <= DBL_MAX` with the two
inclusive vector comparisons `-DBL_MAX <= x` and `x <= DBL_MAX`, combined with the
existing lane masks. All subsequent span decisions and arithmetic are unchanged.

For finite doubles, including both signed zeros and subnormals, both comparisons
are true. Either infinity fails one bound. NaNs fail the ordered comparisons.
This preserves the prior fallback for non-finite coefficients without requiring
a compiler-specific absolute-value intrinsic. Floating exception flags are not
part of the tiler's contract; signaling NaN evaluation may raise invalid with
either formulation. No fast-math or performance claim is introduced.

`test_tiles_finite_portability.py` extracts the actual production predicate and
compiles it with GCC/UBSan. It checks every combination of signed zeros, normal
extrema, subnormals, infinities and signed/signaling NaNs, plus 10000 randomized
three-vector inputs, against `std::isfinite` per lane. This is a targeted test,
not a full game build or GPU acceptance test.
