# Shared native runtime ownership

`native_scene.cmake` is the canonical source target for the native scene painter,
material pipeline, immutable texture resources and retained visual targets.
The Rust Vulkan backend and shader registry are common for every consumer.
The EE recompiler is also shared. `shared_runtime_files.txt` enumerates reusable
runtime units whose platform/game providers are supplied by the consumer.

## Adapter contract

- A game selects `MaterialProfile` when constructing its `Painter`. The default
  preserves the base screen/sprite and alpha/depth behavior. Optional object
  vertices, camera blends, channel/depth states and mip/wrap/AF sampling are
  capabilities of the same renderer, not copies of it.
- `ModelSample`, `Draw`, `Pass`, `ImageMaterial` and `VisualTarget` describe
  immutable render input. Game-specific packet decoders and resource providers
  publish these values; they never replace the common Vulkan implementation.
- The AT game hooks (text, authored effects, scene source, I/O and timing) stay
  in the AT runtime and native game adapter. Other games keep their own
  providers and save-format contracts. Do not mix their memory/event state.
- Providing the mip/AF capability does not automatically regenerate or reinterpret
  original game textures. The adapter decides whether a texture is a complete mip
  chain or an atlas/sprite that must preserve its authored sampling.

A consumer can pin this source revision and build the common target without
applying patches. Test the actual adapter with both stock and extended material
profiles; cross-game ports must validate the game-specific I/O and render inputs.
