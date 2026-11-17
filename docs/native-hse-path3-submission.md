# Original HSE PATH3 submission boundaries

`tests/test_native_hse_path3.py` replaces the earlier packet-flush and palette-DMA fixture shortcuts with five digest-pinned original source slices:

- `0x10694C..0x106A0C`: packet flush, including the actual display double-buffer switch.
- `0x33E340..0x33E4C0`: palette setup and payload submissions.
- `0x33F840..0x33F8B8`: normal DMA send.
- `0x33F350..0x33F3C0`: DMA wait.
- `0x33F448..0x33F470`: DMA address conversion.

The source executes against a bounded synchronous MMIO sink accepting only GIF channel CHCR/MADR/QWC registers and normal-send CHCR `0x101`. Each submission copies its payload immediately. At source X=320, 321 and 322 the seven submissions, including two 96-byte palette setups and two 512-byte palette payloads, reconstruct the exact complete GIF stream from the independent existing HSE state oracle. Original source writes and reads select and alternate the two packet buffers. The complete stream midpoint and existing 13-sprite state checks remain in the predecessor fixture.

Fixture-local source kinds distinguish packet flush and palette upload *before* CHCR submission. No PATH1/VU model token is reused. They classify the executing source service, not exclusive actor ownership: a packet buffer may already contain earlier state or another actor's commands. Neither a current HSE owner nor its eventual completed receipt can safely label the entire flush. A live adapter still needs proven packet-range ownership, lifetime and submission ordering, including the bytes remaining after the wrapper returns.

This is a source-backed submission fixture, not a production DMA transport or live asynchronous completion test. Sync service calls at `0x33FA78`, `0x33DD00`, `0x32D808` and the existing `0x343360` service boundary remain explicit controlled boundaries. Unknown service entries and timeout paths fail; busy/channel hardware completion is modeled synchronously. The two RAM packet buffers, texture residency, initial display state and image-upload prefix are controlled inputs. Actual DMA routing to the game renderer, source-owned scene admission, camera identity and live interpolation remain disabled/unproven. No scheduler, save or production defaults change.

Private ELF, generated source, TIM/HSE assets and captured packets are not published. Only this authored fixture and documentation belong in Git.
