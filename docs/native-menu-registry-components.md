# UI identities and pinned source-menu registry

This is a behavior-preserving extraction, not another menu feature or a PS2-shaped native UI API.

## Boundaries

- `at1_ui_owner.hpp` contains only the existing UI-owner enum. It has no includes, guest addresses, RAM, CPU, renderer, or transport dependency. Its qualified type identity, implicit underlying type, enumerator order and values remain unchanged to preserve the current ABI. The historical namespace does not introduce a platform dependency.
- `at1_source_menu_registry.hpp` is explicitly a **source adapter**. It owns the eight existing pinned menu descriptors, 48 stage initializer/update pairs, callback arrays, object sizes, and lookup. Guest addresses remain here rather than becoming part of a native PC component contract.
- The coordinator consumes the registry but still owns every source/lifetime/phase/admission and acknowledged-presentation check. A descriptor match does not authorize an action. No input or drawing behavior changes.

The registry is read-only, header-only, and uses standard C++20. Its source addresses are authored contracts, not copied game assets. Mirrors, runtime staging and source receipt inventory include both headers.

## Regression evidence

`test_menu_registry_components.py` compiles an isolated ASan/UBSan differential fixture against the frozen pre-extraction registry. It checks all 26 owner ordinals, underlying type/size/alignment, descriptor layout, all eight records and 48 stage pairs, preserved order, repeated lookup stability, and unknown-owner refusal across 66 lookup values. It separately verifies dependency-free identity, mirrors and both staging inventories.

The existing shared coordinator, menu instrumentation and producer-contract tests remain unchanged and exercise the actual source handlers. This extraction does not qualify new menus, rendered pixels, or save mutations.
