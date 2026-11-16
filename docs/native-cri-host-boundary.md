# Native CRI host boundary

## Evidence and address convention

Reviewed against TheBozos/BozoEngine commit
`c4fadec01b475d95d0613fe6bf74a0d778da408d` (`CompiledLibraries`, `Libsd`,
`Mixer`, and SDK library headers). Private `cri_adxi.irx` SHA-256:
`0ec1993f5aaeda6e0c2cc2a1ba062d6b05b0386a0d5bb815757a17df701e3127`.

Qualification relocation base is **0x100000**, image size **0x16200**,
entry **base + 0x57c**, GP **base + 0x157c0**. These are qualification
addresses, not a promise that the running game's dynamically relocated module
occupies this region. All offsets below are relative to that base.
The private translator admitted 312 functions with zero rejected functions;
translation is not proof of playback correctness. No proprietary bytes or
generated game code belong in the source repository.

## Imported SDK surface

All 44 imports have ordinal handlers in the pinned upstream native host:

| Library | Ordinals |
| --- | --- |
| libsd | 4, 5, 6, 11, 17, 18, 19, 20, 26, 28 |
| intrman | 17, 18 |
| loadcore | 5 |
| sifcmd | 14, 16, 17, 19, 22, 24, 25 |
| sifman | 5, 7, 29 |
| stdio | 4 |
| sysclib | 8, 11, 12, 14, 19, 20, 23, 29, 30, 36 |
| thbase | 4, 5, 6, 10, 20 |
| thsemap | 4, 5, 7, 8 |
| vblank | 5 |

The module has no export table. Its task at offset `0x7d4` registers RPC
service **0x90000200**, handler offset **0x720**, request buffer **0xe190**.
Commands 0 and 1 return the supplied buffer unchanged. Command 2 configures a
stream slot from four words; command 3 clears a caller-specified native record.
Commands 0x400–0x43f use a mutable callback table. Do not use these latter
commands as an unqualified startup probe.

## Adapters and contracts still required

* Owned EE RAM/Guest/clock and SIF request bridge. Validate complete input and
  reply ranges before executing a request; cap request size to the actual CRI
  buffer, not merely the native 2 MiB memory extent. Upstream generic server
  copy does not know the CRI buffer's capacity.
* Native linked functions use qualification addresses and independent storage.
  They must not consume pointers to the legacy IOP's differently relocated
  memory. Translate/copy only explicitly classified arguments.
* Native-to-EE bulk copies require an attached RAM view. Imported sifman 7
  accepts at most 32 descriptors and only attributes zero; copies are
  synchronous after validation of the entire batch.
* Reverse RPC (`sifcmd` 16) requires a bound EE service. Wrappers at offsets
  0x850/0x8c4 exist; their actual reachability was not established. Fail closed
  rather than inventing a successful response.
* Upstream clock is EE cycles divided by eight; WaitVblankEnd uses logical
  60 Hz, not the displayed frame. Default audio completion delay is 2000 IOP
  ticks; ready-completion is a separate opt-in policy. Qualify timing and
  callback GP/reentrancy against actual AT1 consumers before enabling output.
* There must be one PCM output owner. Native mixer and legacy SPU must not both
  drive the same stream. Ring halves, transfer status, refill, pause and stop
  semantics require dedicated integration tests.
* Reset clears the host's SIF server and binding maps. Keep those maps owned by
  the session; do not lend the global game maps to this host. There is no
  upstream snapshot/restore API. State-load requires an explicit strategy.

## Safe next runtime step

Build an opt-in, headless session using the actual privately generated linked
CRI and pinned native host services. Start the exact qualified image, observe
registration of 0x90000200, submit a bounded command-0/1 patterned echo request,
verify its reply, then reset and repeat startup/registration/echo. Assert that
old callbacks/bindings cannot survive reset or destruction. Keep the legacy
playback route unchanged; this proves startup and control transport, not audio.

A narrow SDK adapter may replace Bozo's full Libraries/Guest/dispatcher with
owned bounded EE RAM, explicit clock, heap and SIF maps. Removing unused disc
handlers must leave unknown imports fail-closed. Do not silently substitute
no-op handlers for imported services.

## Implemented control-plane qualification

`iop/native_cri_session.hpp/.cpp` now provides an explicit owned Session over
caller-owned 32 MiB EE RAM and a caller-supplied scheduler clock. The session
owns its native host/tasks/SIF maps. It admits only the pinned CRI image layout,
entry, GP, image fingerprint and import-table fingerprint, followed by Bozo's
linked-code registration check. Unsupported images fail before execution.

The actual module starts and registers RPC `0x90000200`. `control_handler()`
returns the real existing `ps2::sif::HleServer` ABI, but does **not** register it
or replace the guest server. Only qualified commands 0/1, with at most 16 bytes
and a response no larger than the input, are allowed. Both EE spans are checked
before executing the handler. Echo replies come from the real linked CRI
handler, not a fabricated native response. Native function calls increase.

Reset drops only this session's host and invalidates old callbacks by generation.
Callbacks hold a weak reference, so they cannot outlive the session. Clock
regression fails closed; resetting creates a new clock origin. No PCM is sent
to a device, no production save-state is changed, and no active legacy server
is stolen. Bozo's private mixer remains solely internal for libsd startup.

The runtime CMake option `AT1_NATIVE_CRI_CONTROL` is OFF by default; it compiles
the adapter and owned native host only for fresh desktop builds. It does not
activate transport. Production admission, a save-state policy and verified
stream ownership are still required before registering this callback globally.
The current callback is intentionally unsuitable for replacing the full game
RPC service because stream commands are explicitly rejected.

Reproduce full private-input runtime qualification:

```sh
AT1_MODULES_FP=/path/to/modules.fp python -m unittest discover -s tests -p test_native_cri_session.py -v
```

The test builds real generated CRI source locally with C++20/UBSan and verifies
startup, both control echoes, invalid spans/commands, reset/restart and expired
callback ownership. Without private input, public CI still tests the bounded
RAM/clock/heap bridge and skips only the retail host test. No test game bytes
or generated game source is committed.
