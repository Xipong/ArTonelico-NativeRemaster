# Source motion feeding owned HSE receipts

`tests/test_native_hse_source_motion.py` replaces manual endpoint-position writes in the private owner/lifecycle fixture with the original source motion step at `0x1387FC..0x1388D4`. The motion state is the enclosing owner's +1888 block; its +16 position is exactly the +1904 position consumed by the original HSE wrapper. The step uses the unchanged runtime VU vector operations, not a host reimplementation.

A controlled initial state starts at X=320, velocity X=1, zero acceleration, a two-step countdown and terminal target X=322. Original source execution produces 320, 321 and 322. After each step the actual wrapper and dormant ownership adapter execute, and complete original HSE GIF streams match the independently drawn three-position oracle. Final XY/Z, owner epochs, one-shot receipts and reset invalidation remain checked. Renderer calls do not decrement the motion countdown.

Additional source cases check that an inactive motion preserves both position and countdown; acceleration is applied after the old velocity advances position (10→11→13→16); and repeated calls after completion do not keep moving. The terminal target-copy path is executed, not simulated by the test.

The initial motion state and scheduling of its calls are controlled fixture inputs. This does not execute the complete `0x1DB0B8` owner update, its dispatcher, all alternate motion modes, the live VBlank scheduler or a whole battle scene. It demonstrates an actual source-motion→owner-wrapper→real-HSE→owned-receipt chain, not automatic interpolation at monitor refresh. No renderer or presentation callback is made responsible for advancing motion, and runtime enablement/defaults are unchanged.

The targeted fixture uses GCC with `-mavx2` for the existing production VU4 implementation, matching the available test CPU. It does not modify the runtime's non-AVX2/compiler path. Private ELF, HSE/TIM inputs, generated source and packets stay outside Git. Only authored test and documentation are published.
