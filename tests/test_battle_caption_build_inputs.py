"""Production build admission must bind both new caption headers and mirrors."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
def module(name):
    spec=importlib.util.spec_from_file_location(name,ROOT/'tools'/f'{name}.py')
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m

class CaptionBuildInputs(unittest.TestCase):
    def test_builder_and_exporter_inventory(self):
        b=module('build_windows');p=module('package_port')
        for header in ('at1_battle_names.hpp','at1_battle_commands.hpp','at1_caption_transport.hpp'):
            self.assertIn(header,p.TEXTURE_LABEL_NATIVE_FILES)
            self.assertEqual(b.TEXTURE_LABEL_NATIVE_SOURCES['native/'+header],'runtime/include/'+header)

    def test_material_support_header_follows_gpu_consumer(self):
        b=module('build_windows')
        with tempfile.TemporaryDirectory() as tmp:
            runtime=Path(tmp)
            consumer=runtime/'runtime/src/gs/gpu/gpu.cpp'
            consumer.parent.mkdir(parents=True)
            consumer.write_text('#include "at1_battle_materials.hpp"\n')
            self.assertEqual(b.host_support_sources(runtime),
                             {'native/at1_battle_materials.hpp':'runtime/include/at1_battle_materials.hpp'})

    def test_actual_build_admission_rejects_missing_or_drifted_header(self):
        b=module('build_windows')
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);project=root/'project';runtime=root/'runtime'
            sources={**b.SYSTEM_NATIVE_SOURCES,**b.TEXTURE_LABEL_NATIVE_SOURCES}
            for public,mirror in sources.items():
                for path in (project/public,runtime/mirror):
                    path.parent.mkdir(parents=True,exist_ok=True);path.write_text('// fixture '+public+'\n')
            (runtime/'CMakeLists.txt').write_text('runtime/src/at1_system_menu.cpp\nruntime/src/at1_texture_labels.cpp\n')
            b.__file__=str(project/'tools/build_windows.py')
            accepted=b.validate_native_sources(runtime,texture_label_hooks=True)
            for header in ('at1_battle_names.hpp','at1_battle_commands.hpp','at1_caption_transport.hpp'):
                self.assertIn('native/'+header,accepted)
                path=runtime/'runtime/include'/header;original=path.read_bytes()
                path.unlink()
                with self.assertRaisesRegex(ValueError,'missing'):b.validate_native_sources(runtime,texture_label_hooks=True)
                path.write_bytes(original+b'// stale mirror\n')
                with self.assertRaisesRegex(ValueError,'mismatch'):b.validate_native_sources(runtime,texture_label_hooks=True)
                path.write_bytes(original)
            self.assertEqual(accepted,b.validate_native_sources(runtime,texture_label_hooks=True))
if __name__=='__main__':unittest.main()
