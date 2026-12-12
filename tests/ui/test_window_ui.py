"""Modern logical UI ownership, exact source frames and native present receipts."""
from ui_component import ASAN, component


test_window_ui_cpu = component('window_ui', includes=('native',), timeout=90).test(environment=ASAN)
