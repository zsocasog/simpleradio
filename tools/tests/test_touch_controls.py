"""Replay touch gesture cases at compile time with the ESP32 toolchain."""
from pathlib import Path
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]


class TouchControlsTests(unittest.TestCase):
    def test_contacts_and_input_handover(self):
        compiler = shutil.which('xtensa-esp32s3-elf-g++')
        if not compiler:
            folder = Path.home() / '.platformio/packages/toolchain-xtensa-esp-elf/bin'
            compiler = next((str(path) for name in ('xtensa-esp32s3-elf-g++', 'xtensa-esp32s3-elf-g++.exe')
                             if (path := folder / name).is_file()), None)
        if not compiler:
            self.skipTest('Install the ESP32-S3 toolchain to run the touch gesture cases')
        result = subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-DHAS_TOUCH=1',
                                 '-fsyntax-only', 'tools/tests/touch_controls.cpp'],
                                cwd=ROOT, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
