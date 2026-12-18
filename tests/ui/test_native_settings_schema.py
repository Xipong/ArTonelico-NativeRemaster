"""Native settings reject obsolete input and retain real menu transactions."""
from ui_component import HOST, WARNINGS, component


test_retired_video_settings_and_real_menu_transaction = component(
    'native_settings_schema', includes=(HOST, 'native'), flags=WARNINGS, compiler_env=None, timeout=60,
).test(args=lambda work: (work,), timeout=10)
