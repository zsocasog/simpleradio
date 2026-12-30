"""Exercise the local IPv6 policy with a fake Wi-Fi station and TCP/IP task."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class DiscoveryLinkTests(unittest.TestCase):
    def test_local_only(self):
        compiler = shutil.which('g++') or shutil.which('clang++')
        zig = ROOT / '.pio/tests/host-tools/ziglang/zig.exe'
        if not compiler and not zig.is_file():
            self.skipTest("Host C++ compiler required")
        command = [compiler] if compiler else [str(zig), 'c++']
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / ('link.exe' if os.name == 'nt' else 'link')
            src = ROOT / 'src/wifi/discovery_link.cpp'
            template = Path(__file__).with_name('discovery_link.cpp.in').read_text(encoding='utf-8')
            code = '\n'.join(line for line in src.read_text(encoding='utf-8').splitlines()
                             if not line.startswith('#include'))
            test = Path(work) / 'link.cpp'
            test.write_text(template.replace('// LINK_POLICY', code), encoding='utf-8')
            subprocess.run([*command, '-std=c++17', '-O1', '-UNDEBUG', '-Wall', '-Wextra',
                            '-Werror', '-I', ROOT, test, '-o', exe],
                           check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=15)
