# Modifiable native input subsystems

This is a behavior-preserving decomposition, not another screen capability.
Existing owners, hit geometry, wide restrictions, original handlers, frame
freshness and input priority are unchanged.

## Current boundaries

- Host device capture: `host/desktop_pointer.hpp`, keyboard policy, keymap and
  window input code. Produces device-independent pointer/navigation actions.
- Presentation transport: `at1_presentation_exchange.hpp`. Owns only the bounded
  cross-thread submitted-image queue, render acknowledgements and ACK watermark.
- Source adapters: `at1_*_pointer` modules. Observe original lifetime/geometry and
  prepare semantic requests without replacing game rules.
- Coordinator: `at1_desktop_pointer`. Still owns modal arbitration, source-owner
  admission, snapshot freshness and routing to original semantic handlers.
- Original execution boundary: checked kernel setters and pinned generated hooks.
  These remain authoritative for selection and gameplay transitions.

## First extraction: PresentationExchange

`PresentationExchange<Record, Capacity>` accepts an immutable submitted record,
acknowledges an exact known frame from the render thread, and drains acknowledged
records on the EE thread. It has no guest RAM, device, geometry, owner registry or
callback dependency. The coordinator supplies its existing `Submitted` record and
capacity three. The original first-free insertion, physical-slot drain order,
monotonic ACK acceptance and queue-full refusal are retained. Sorting and stale
owner rejection remain in the coordinator. Revocation clears pending images but
preserves the ACK watermark, exactly as before.

The only data the render callback accesses are now private to the exchange.
Source-owner cleanup after revocation remains EE-owned; shortening the transport
lock to its own state introduces no concurrent access to those owner fields.
The new header is included in both staging and the adapter-source receipt, so an
old generated package cannot silently omit or mismatch the extracted dependency.

## Verification and next boundaries

A standalone differential test compares 100,000 operations against the previous
coordinator policy, plus bounded overflow, unknown/retired ACK, failed presentation,
watermark-preserving clear and real EE/render-thread handoff cases. Existing
source/coordinator regressions remain the acceptance gate for the extraction.
These are CPU tests, not a game build or live GPU acceptance.

Future changes should separate modal arbitration and semantic action routing
behind narrow interfaces, with the same original-handler and owner regressions.
That work must not silently normalize different screen policies or grant new
input admission. A source adapter's lifetime proof is not interchangeable with a
presentation ACK, and a rendered image is not authorization to run a gameplay
transaction.
