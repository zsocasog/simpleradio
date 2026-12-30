"""Verify the S3 monitor workaround against the installed Arduino driver."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from hwcdc_poll import hwcdc_object, poll_tokens

PACKAGES = Path.home() / '.platformio/packages'
CORE = PACKAGES / 'framework-arduinoespressif32/cores/esp32/HWCDC.cpp'


class MonitorTests(unittest.TestCase):
    def test_legacy_core_untouched_and_unfamiliar_token_handling_rejected(self):
        self.assertEqual(poll_tokens('legacy'), 'legacy')
        with self.assertRaises(RuntimeError):
            poll_tokens('USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1')

    @unittest.skipUnless(CORE.is_file(), 'Arduino HWCDC source unavailable')
    def test_project_local_copy_masks_only_poll_requests(self):
        original = CORE.read_bytes()
        build, node = Mock(), Mock()
        node.srcnode.return_value.get_abspath.return_value = str(CORE)
        build.BoardConfig.return_value = {'build.mcu': 'esp32c3'}
        self.assertIs(hwcdc_object(build, node), node)
        build.BoardConfig.return_value = {'build.mcu': 'esp32s3'}
        build.get.return_value = []
        with tempfile.TemporaryDirectory() as folder:
            build.subst.return_value = folder
            hwcdc_object(build, node)
            path = Path(build.Object.call_args.args[0])
            self.assertEqual(path.parent.parent, Path(folder))
            code = path.read_text(encoding='utf-8')
        self.assertEqual(original, CORE.read_bytes())
        begin = code.split('void HWCDC::begin(', 1)[1]
        mask = re.search(r'intr_mask\s*=\s*([^;]+);', begin).group(1)
        self.assertEqual([x.strip() for x in mask.split('|')], [
            'USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY',
            'USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT',
            'USB_SERIAL_JTAG_INTR_BUS_RESET'])
        self.assertIn('usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_BUS_RESET | '
                      'USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1);', code)
        before = CORE.read_text(encoding='utf-8')
        self.assertEqual(code[code.index('size_t HWCDC::write('):],
                         before[before.index('size_t HWCDC::write('):])

    @unittest.skipUnless(CORE.is_file(), 'Arduino HWCDC source unavailable')
    def test_native_connection_detection_with_latched_polls(self):
        compiler = shutil.which('xtensa-esp32s3-elf-g++') or next(
            (PACKAGES / 'toolchain-xtensa-esp-elf/bin').glob('xtensa-esp32s3-elf-g++.exe'), None)
        if not compiler:
            self.skipTest('ESP32-S3 compiler unavailable')
        source = poll_tokens(CORE.read_text(encoding='utf-8'))
        constants = '\n'.join(re.findall(r'static const int64_t HWCDC_\w+ = \d+;', source))
        check = re.search(r'bool HWCDC::isCDC_Connected\(\) (\{.*?\n\})', source, re.S).group(1)
        fixture = Path(__file__).with_name('hwcdc_poll.cpp.in').read_text(encoding='utf-8')
        fixture = fixture.replace('@TIMING@', constants).replace('@CHECK@', check)
        result = subprocess.run([compiler, '-x', 'c++', '-std=c++17', '-fsyntax-only', '-'],
                                input=fixture, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
