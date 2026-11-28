"""One host action stream, exercised without SDL or game input polling."""
from pathlib import Path
import os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class NativeActionQueue(unittest.TestCase):
    def test_device_stream_and_overflow(self):
        with tempfile.TemporaryDirectory() as directory:
            exe=Path(directory)/'queue'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),
                str(ROOT/'tests/input/native_action_queue.cpp'),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    def test_actual_pc_menu_consumer(self):
        source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
        consumer=source[source.index('void native_menu_action('):source.index('void drain_native_actions() {')]
        fixture=(ROOT/'tests/input/native_menu_events.cpp').read_text().replace('/*NATIVE_MENU_CONSUMER*/',consumer)
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory);cpp=path/'menu.cpp';cpp.write_text(fixture);exe=path/'menu'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),str(cpp),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
if __name__=='__main__':unittest.main()
