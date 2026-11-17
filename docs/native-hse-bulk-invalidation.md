# Actual HSE receipt / observed CDVD invalidation fixture

`test_native_hse_bulk_invalidation.py` connects the original pinned HSE owner
wrapper and normal PATH3 source fixture to the dormant bulk epoch. Its glue is
**test-only**: a temporary copy of `at1_hse_dma_hooks.hpp` captures a nonzero
bulk stamp at admission and checks it at every existing validation boundary,
including before handing out the copied batch. Runtime HSE hooks are unchanged.

The positive path retains the existing 13-sprite oracle, exact complete original
GIF streams at source X=320/321/322, and ordered midpoint replacement check.
Three refusal paths exercise an observed bulk write, disabled observation and a
new quiescent configuration epoch. Failed `take` leaves its output sentinel
unchanged, and the independent owner receipt remains available instead of being
silently consumed by failed provisional acceptance.

For the bulk case, the actual modified CDVDFSV `read_to_ee` body performs a
same-value 2048-byte native-stream transfer into unrelated bounded fixture RAM
between the completed wrapper and its late flush. The vector-backed RAM spelling
is adapted, and the disc service is controlled; the production write scope and
copy body are used unchanged. Destination bytes are compared before/after.
The complete original GIF stream still matches its source oracle, but the
provisional batch is refused. This deliberately demonstrates conservative
invalidation, not only a memcmp-based change detector.

There is no real disc I/O scheduling in this fixture, no live scene capture,
no GPU replay in this test and no production epoch enable/consumer added.
Other writers remain uncovered. This integration does not establish full
packet-buffer/resource/camera ownership or permission to enable interpolation.
Only authored test glue and documentation are public; private ELF/HSE/GIF inputs
and outputs remain outside Git.
