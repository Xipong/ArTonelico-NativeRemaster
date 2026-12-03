from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import sys
import tempfile
import unittest


trial = Path(sys.argv[1])
sys.path.insert(0, str(trial / 'tests/rendering/presentation'))
sys.path.insert(0, str(trial / 'tests'))
import test_gpu_present_ack as gpu
import test_host_presentation as host


gpu.ThreadPoolExecutor = lambda *args, **kwargs: ThreadPoolExecutor(max_workers=1)
suite = unittest.TestSuite([
    host.HostPresentation('test_clocked_original_waits_passively_with_bounded_slices'),
    gpu.GPUPresentAcknowledgementCPU('test_early_win32_vulkan_acquire_preserves_admission_and_retirement'),
    gpu.GPUPresentAcknowledgementCPU('test_clocked_win32_vulkan_originals_preserve_cadence_during_acquire'),
    gpu.GPUPresentAcknowledgementCPU('test_vulkan_fifo_acquire_releases_render_owner_until_the_exact_drawable'),
    gpu.GPUPresentAcknowledgementCPU('test_vulkan_fifo_acquire_preserves_native_motion_turns'),
    gpu.GPUPresentAcknowledgementCPU('test_device_loss_during_worker_acquire_fails_its_exact_source'),
])
os.environ['AGENT_OUT_DIR'] = tempfile.mkdtemp(prefix='at1-early-acquire-fixtures-', dir=trial.parent)
os.environ['CXX'] = '/home/xipong/.local/bin/clang++'
print('Artifacts:', os.environ['AGENT_OUT_DIR'], flush=True)
sys.exit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
