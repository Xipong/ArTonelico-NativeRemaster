from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'native/hal/src/interlock.rs'
source = path.read_text(encoding='utf-8')
old = '''    if let Some(vulkan) = adapter.raw.as_any().downcast_ref::<hal::vulkan::Adapter>() {
        if supports_ordered_images(adapter, vulkan) {'''
new = '''    if std::env::var_os("AT1_VULKAN_MAP_INTERLOCK_QA").is_some_and(|value| value == "1") {
        if let Some(vulkan) = adapter.raw.as_any().downcast_ref::<hal::vulkan::Adapter>() {
        if supports_ordered_images(adapter, vulkan) {'''
end = '''            return Ok((opened.into(), true));
        }
    }
    adapter'''
new_end = '''            return Ok((opened.into(), true));
        }
        }
    }
    adapter'''
if source.count(old) != 1 or source.count(end) != 1:
    raise ValueError('HAL extension open call changed')
source = source.replace(old, new).replace(end, new_end)
start = source.index('        if supports_ordered_images(adapter, vulkan) {')
finish = source.index('        }\n        }\n    }', start) + len('        }')
source = source[:start] + '\n'.join('    ' + line for line in source[start:finish].splitlines()) + source[finish:]
source = source.replace('field_interlock_begin', 'map_interlock_begin').replace('field_interlock_end', 'map_interlock_end')
path.write_text(source, encoding='utf-8', newline='\n')

header = Path(sys.argv[1]) / 'native/hal/include/at1/hal.h'
content = header.read_text(encoding='utf-8').replace('field_interlock_begin/end', 'map_interlock_begin/end')
header.write_text(content, encoding='utf-8', newline='\n')
