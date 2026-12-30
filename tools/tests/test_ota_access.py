"""OTA admission across cores and ownership of the one internal sector."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from ota_buffer import internal_sector


class OtaAccessTest(unittest.TestCase):
    def test_internal_sector_and_matching_free(self):
        source = Path.home() / '.platformio/packages/framework-arduinoespressif32/libraries/Update/src/Updater.cpp'
        if not source.exists():
            self.skipTest("Arduino Update source unavailable")
        original = source.read_text(encoding="utf-8")
        code = internal_sector(original)
        self.assertEqual(code.count("heap_caps_malloc(SPI_FLASH_SEC_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)"), 1)
        self.assertEqual(code.count('heap_caps_free(_buffer);'), 1)
        self.assertNotIn('delete[] _buffer;', code)
        self.assertEqual(code.split('bool UpdateClass::_writeBuffer(', 1)[1],
                         original.split('bool UpdateClass::_writeBuffer(', 1)[1])
        with self.assertRaises(RuntimeError):
            internal_sector(code)

    def test_access_drain_and_timeout(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        zig = ROOT / '.pio/tests/host-tools/ziglang/zig.exe'
        if compiler:
            cmd = [compiler]
        elif zig.is_file():
            cmd = [str(zig), 'c++']
        else:
            self.skipTest("Host C++ compiler required")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / ('access.exe' if os.name == 'nt' else 'access')
            subprocess.run([*cmd, '-std=c++17', '-O2', '-UNDEBUG', '-pthread', Path(__file__).with_name('ota_access.cpp'),
                            '-o', exe], check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=40)
