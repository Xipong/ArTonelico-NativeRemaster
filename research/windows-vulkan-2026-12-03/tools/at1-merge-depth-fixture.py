from pathlib import Path
import sys


checkout = Path(sys.argv[1])
fixture = checkout / 'tests/rendering/materials/native_pc_materials_pixels.inc'
source = fixture.read_text(encoding='utf-8')
start = '<<<<<<< HEAD\nvoid clipped_direct_field_coverage()'
split = '=======\nvoid qmap_raster_depth_case('
end = '>>>>>>> cab6dbca (Test raster depth for front-facing Qmap sprite coverage)\n'
for marker in (start, split, end):
    if source.count(marker) != 1:
        raise ValueError(f'Cannot resolve marker {marker!r}')
fixture.write_text(source.replace(start, 'void clipped_direct_field_coverage()')
                   .replace(split, '}\n\nvoid qmap_raster_depth_case(').replace(end, ''), encoding='utf-8', newline='\n')
