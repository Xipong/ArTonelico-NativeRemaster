from pathlib import Path
import sys


root = Path(sys.argv[1])


def edit(relative, replacements):
    file = root / relative
    contents = file.read_text(encoding='utf-8')
    for before, after in replacements:
        if contents.count(before) != 1:
            raise RuntimeError(f'{relative}: expected one occurrence of {before!r}')
        contents = contents.replace(before, after)
    file.write_text(contents, encoding='utf-8', newline='\n')


edit('tests/rendering/presentation/test_gpu_present_ack.py', [
    ("    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)",
     "    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)\n"
     "    env.pop('AT1_VULKAN_SOURCE_HANDOFF_QA', None)"),
    ("        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'",
     "        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'\n"
     "        env['AT1_VULKAN_SOURCE_HANDOFF_QA'] = '1'"),
])
edit('tests/rendering/presentation/gpu_present_slow_fixture.hpp', [
    ('        advance(due);\n        check(hp::source_edge.release(frame),"production gate was consumed prematurely");',
     '        check(protected_source_acquire_until()==PresentationClock::time_point{},\n'
     '              "early acquire held native work before the source edge");\n'
     '        advance(due);\n'
     '        check(protected_source_acquire_until()==PresentationClock::time_point{},\n'
     '              "native work slept behind an unreleased source");\n'
     '        check(hp::source_edge.release(frame),"production gate was consumed prematurely");\n'
     '        check(protected_source_acquire_until()==due+1ms,"due source lost its bounded drawable handoff");\n'
     '        advance(due+1ms);\n'
     '        check(protected_source_acquire_until()==PresentationClock::time_point{},\n'
     '              "unresolved acquire held native work beyond the handoff budget");'),
])
edit('docs/rendering/presentation/presentation-timing.md', [
    ('также использует синхронный допуск.\n\n<a id="mixed-native-scene-submission-and-terminal-surface-errors"></a>',
     'также использует синхронный допуск.\n\n'
     '`AT1_VULKAN_SOURCE_HANDOFF_QA=1` резервирует до 1 мс для просроченного\n'
     'оригинала, пока его точный drawable принадлежит потоку acquire.\n'
     'Оконный владелец возвращается к допуску Present перед следующим тяжёлым\n'
     'native-сообщением и пробуждается при готовности drawable. Заполненное\n'
     'кольцо, истечение резерва и смена источника снимают этот приоритет.\n\n'
     '<a id="mixed-native-scene-submission-and-terminal-surface-errors"></a>'),
])
edit('config/code-owners.json', [
    ('"symbols": ["LiveSubmissions", "publish_display", "present_scheduled_picture", "present"]',
     '"symbols": ["LiveSubmissions", "publish_display", "present_scheduled_picture", "protected_source_acquire_until", "present"]'),
])
