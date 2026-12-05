from pathlib import Path
import re
import sys


checkout = Path(sys.argv[1])
pattern = re.compile(r'^<<<<<<< HEAD\n(.*?)^=======\n(.*?)^>>>>>>> [0-9a-f]+ \([^\n]+\)\n', re.MULTILINE | re.DOTALL)
launcher = checkout / 'tools/windows_private_launch.ps1'
source = launcher.read_text(encoding='utf-8')
if '<<<<<<< HEAD' in source:
    def merge_env(match):
        found = re.findall(r'"(AT1_[A-Z0-9_]+)"', match[1] + match[2])
        if not found or re.sub(r'"AT1_[A-Z0-9_]+"|[\s,]', '', match[1] + match[2]):
            raise ValueError('Unexpected launcher conflict')
        names = list(dict.fromkeys(found))
        lines = [','.join(f'"{value}"' for value in names[start:start + 3]) for start in range(0, len(names), 3)]
        return ',\n'.join('            ' + line for line in lines) + ('\n' if not match[1].strip().endswith(',') else ',\n')
    launcher.write_text(pattern.sub(merge_env, source), encoding='utf-8', newline='\n')

fixture = checkout / 'tests/rendering/presentation/test_gpu_present_ack.py'
source = fixture.read_text(encoding='utf-8')
if '<<<<<<< HEAD' in source:
    before = pattern.search(source)
    if not before or 'AT1_VULKAN_SOURCE_LEAD_QA' not in before[1] or 'AT1_VULKAN_SOURCE_HANDOFF_QA' not in before[2]:
        raise ValueError('Unexpected GPU fixture conflict')
    merged = '''    env.pop('AT1_VULKAN_SOURCE_LEAD_QA', None)
    env.pop('AT1_VULKAN_SOURCE_HANDOFF_QA', None)
    if args and args[0] == 'vulkan-early-acquire':
        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'
        env['AT1_VULKAN_SOURCE_HANDOFF_QA'] = '1'
    if args and args[0] == 'vulkan-source-lead':
        env['AT1_VULKAN_SOURCE_LEAD_QA'] = '1'
'''
    fixture.write_text(source[:before.start()] + merged + source[before.end():], encoding='utf-8', newline='\n')
