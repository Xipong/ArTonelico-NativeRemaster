from pathlib import Path
import sys
import unittest

trial, binary = map(Path, sys.argv[1:])
sys.path.insert(0, str(trial / 'tests/rendering/presentation'))
import test_gpu_present_ack as gpu

gpu.GPUPresentAcknowledgementCPU.setUpClass = classmethod(lambda cls: setattr(cls, 'binary', binary))
suite = unittest.defaultTestLoader.loadTestsFromTestCase(gpu.GPUPresentAcknowledgementCPU)
sys.exit(not unittest.TextTestRunner(verbosity=1).run(suite).wasSuccessful())
