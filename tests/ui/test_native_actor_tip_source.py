"""Actor layout publishes one completed native tip under its exact source owner."""
from ui_component import NO_LEAKS, component


test_native_actor_tip_source = component('native_actor_tip_source', flags=('-g',), timeout=60).test(environment=NO_LEAKS)
