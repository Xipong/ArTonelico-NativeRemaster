"""HUD ownership and input geometry travel with completed native source draws.

Actual retail producer arithmetic is covered by the UI/font AOT differential
fixtures. This test exercises the production ownership observers and native
scopes under controlled caller/list memory, without scratch packet witnesses."""
from ui_component import NO_LEAKS, hud


test_native_hud_source = hud('native_hud_source').test(environment=NO_LEAKS, timeout=90)
