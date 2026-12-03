from pathlib import Path
import sys


gpu = Path(sys.argv[1]) / 'upstream/runtime/runtime/src/render/gpu/gpu.cpp'
source = gpu.read_text(encoding='utf-8')
head, rest = source.split('void publish_display(const ::at1::display_resources::Turn &turn) {', 1)
body, tail = rest.split('\nvoid publish_surface(', 1)
body = body.replace('const auto source=ps2::renderer::input_source_frame();',
                    'const auto source_frame=ps2::renderer::input_source_frame();')
body = body.replace('"window",source,', '"window",source_frame,')
gpu.write_text(head + 'void publish_display(const ::at1::display_resources::Turn &turn) {' +
               body + '\nvoid publish_surface(' + tail, encoding='utf-8', newline='\n')
