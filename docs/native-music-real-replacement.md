# Source-bound WAV replacement through original game audio queues

This bounded integration fixture connects the existing production source-bound replacement provider to the actual original completion instruction boundary. It does not create another player, device or queue owner and does not change production flags.

A private finite real-disc ADX member (40, 223237 source frames) supplies the original header and first 2048 frames. An authored stereo 48 kHz PCM16 WAV has exactly the full source frame count and a deliberately different, asymmetric 2048-frame prefix. The provider is configured through `configure_game_lossless`; at original `399688`, after actual ADX decoding and before original accounting/publication, `replacement_observe` validates the source binding and replaces only the output PCM spans. The fixture verifies the original decoded samples immediately before the hook and verifies that the hook leaves CPU state unchanged.

The same original service, game capacity callback, job setup, decoder, accounting/callback, circular output queues, publication, deferred PCM DMA producer, descriptor bridge and native IRX/mixer are used. The complete host mixer sample sequence must equal the authored replacement after the source-derived gain stages. Wrong replacement length and wrong source identity instead run all the way through that same path with the original ADX samples unchanged.

## Scope and limitations

Start, reset and header observations establish a supplied source association; this fixture does not execute the original whole AFS startup/read sequence. Compressed-source leases, format context, initial RPC setup, serialized locks, checked DMA copy/status and pump invocations are still controlled test inputs. The test covers a prefix, not the complete track, a physical audio device, real-time onset, save states or a loop seam. Header-time rejection is checked; this does not qualify an audible mid-stream fallback transition.

The WAV is authored test data, not a soundtrack export. Original disc/header/decoded reference/IRX/AOT bytes remain private temporary inputs and are not included in the repository. This does not imply possession or compatibility of a commercial soundtrack. Album arrangement and loop points still need explicit validation; source files at other sample rates need preparation for the 48 kHz contract. Source24 support elsewhere still feeds the existing PCM16 mixer.

Run `tests/test_music_real_replacement.py` with the private input variables used by `test_music_real_arm.py`. The integration uses UBSan; the original coefficient helper also uses ASan. No full game build is performed. Loop replacement remains opt-in and is not exercised by this finite-source fixture.
