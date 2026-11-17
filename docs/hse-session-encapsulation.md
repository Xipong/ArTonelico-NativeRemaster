# Encapsulated actor observation session

The generation ledger, retained receipt, sequence and availability are now
private session storage. Production callers use the existing transition/query
methods. `observe()` returns a value copy for inspection, never a writable view
or a restore operation. There is no mutation backdoor, test flag or state setter.

The public Session template retains its two parameters and the uint64 default
sequence. Member order and types remain ledger, receipt, uint64 sequence, bool
availability. Host checks compare size, alignment and standard-layout status
against the previous storage for synthetic and actual source receipts; these
are not an untested cross-toolchain binary-ABI guarantee.

Publication uses a small checked-counter helper. Tests exercise that helper at
uint64 exhaustion and across a complete uint8 range without altering production
counter width. The session's successful publication, peek, discard, invalidation
and consuming take are compared against the previous implementation over 10,000
operations. No arbitrary sequence injection is exposed to force a test case.

This remains an observation session, not a security or native scene-ownership
boundary. Equal source tickets in distinct instances are not global actor IDs.
The source adapter retains its single instance and unchanged lifecycle/source
validation order. Encapsulation adds no new game function, activation path,
resource lifetime, thread synchronization or numeric-motion change.
