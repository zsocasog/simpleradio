"""Check panel profiles and replay touch gestures with the ESP32 toolchain."""
from pathlib import Path
import shutil
import subprocess
import unittest
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from hardware import generate_hardware


class TouchControlsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which('xtensa-esp32s3-elf-g++')
        if not compiler:
            folder = Path.home() / '.platformio/packages/toolchain-xtensa-esp-elf/bin'
            compiler = next((str(path) for name in ('xtensa-esp32s3-elf-g++', 'xtensa-esp32s3-elf-g++.exe')
                             if (path := folder / name).is_file()), None)
        if not compiler:
            raise unittest.SkipTest('Install the ESP32-S3 toolchain to run the panel tests')
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        generate_hardware(ROOT, folder.name)
        cls.compiler = [compiler, '-I', folder.name, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-fsyntax-only']

    def test_contacts_and_input_handover(self):
        result = subprocess.run([*self.compiler, '-DHAS_TOUCH=1', 'tools/tests/touch_controls.cpp'],
                                cwd=ROOT, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_panel_color_profiles(self):
        for profile, driver, invert, rgb, flags in [
            (1, 9488, 1, 0, []),
            (2, 7796, 0, 0, []),
            (3, 9341, 0, 0, []),
            (2, 7796, 1, 1, ['-DDISPLAY_INVERT_PANEL=1', '-DDISPLAY_RGB_ORDER=1']),
        ]:
            with self.subTest(profile=profile, flags=flags):
                source = f'''#include "src/config/hardware_config.h"
                    static_assert(DISPLAY_DRIVER == {driver});
                    static_assert(DISPLAY_INVERT_PANEL == {invert});
                    static_assert(DISPLAY_RGB_ORDER == {rgb});
                '''
                result = subprocess.run([*self.compiler, f'-DDISPLAY_PROFILE={profile}', *flags, '-x', 'c++', '-'],
                                        cwd=ROOT, input=source, capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
