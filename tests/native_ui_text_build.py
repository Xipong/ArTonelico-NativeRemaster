"""Production UI text translation units for direct native fixture builds."""
from pathlib import Path


def ui_text_sources(root):
    native = Path(root) / 'native'
    return [native / 'at1_ui_text.cpp', *sorted((native / 'ui/text').glob('*.cpp'))]
