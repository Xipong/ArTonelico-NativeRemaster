# Native draw evidence buffer

`at1::input::DrawEvidenceBuffer<Value, Marker>` isolates candidate and collected draw-value storage. It owns a candidate value, opaque draw marker, collected value and collection token. It has standard C++ dependencies only, no source addresses, CPU/RAM access, renderer calls, presentation acceptance or input permissions.

The explicit interface is `begin`, `clear_candidate`, `collect`, `clear_collected`, and `revoke`, with const value accessors. Source adapters decide whether a draw is valid; the coordinator still decides whether a collected value matches a successfully presented frame. The buffer does neither. A marker may be any caller-selected value type; its meaning is not embedded in the API.

Title is the first consumer. Its existing source guards, comparison sites, collection timing and successful-ACK handling are unchanged. Clearing collected evidence leaves the candidate and marker intact. Revocation clears candidate/collected/token but deliberately retains the marker, preserving the previous field-reset nuance. Clearing a candidate does not silently discard collected evidence.

The standalone ASan/UBSan test compares 299,593 observations over all operation sequences up to length six against the original field assignments, including empty values, zero/max tokens and repeated resets. It additionally checks marker retention and a 64-bit native marker. Existing actual-source shared tests exercise Title and its child transitions; mirrors and staging/receipt closure are checked. No new translation unit or feature is introduced.
