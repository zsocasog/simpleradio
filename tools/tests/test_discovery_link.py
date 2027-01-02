"""Exercise the local IPv6 policy, group refresh and mDNS answer timing."""
from pathlib import Path
import os
import runpy
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class DiscoveryLinkTests(unittest.TestCase):
    def test_local_only(self):
        self.run_policy("discovery_link")

    def test_group_refresh(self):
        self.run_policy("discovery_groups")

    def test_address_replies(self):
        self.run_policy("discovery_reply")

    def test_only_audited_responder_enables_private_abi(self):
        supported = runpy.run_path(str(ROOT / 'tools/configure_wifi_tx.py'))['supports_mdns_reply']
        pin = ('  espressif/mdns:\n'
               '    component_hash: 2fa43caa78cc170842255bc7bf71f306bc815cae12e9496bfb12372423019ac7\n'
               '    dependencies:\n    - name: idf\n    version: 1.15.1\n')
        self.assertTrue(supported(pin))
        for other in ('', pin.replace('1.15.1', '1.15.2'), pin.replace('2fa43caa', '00000000'),
                      pin.replace('mdns:', 'different:'), '  espressif/mdns:\n    version: 2\n  other:\n' + pin[pin.index('    component_hash:'):]):
            self.assertFalse(supported(other))

    def run_policy(self, name):
        compiler = shutil.which('g++') or shutil.which('clang++')
        zig = ROOT / '.pio/tests/host-tools/ziglang/zig.exe'
        if not compiler and not zig.is_file():
            self.skipTest("Host C++ compiler required")
        command = [compiler] if compiler else [str(zig), 'c++']
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / ('link.exe' if os.name == 'nt' else 'link')
            src = ROOT / 'src/wifi' / (name + '.cpp')
            template = Path(__file__).with_name(name + '.cpp.in').read_text(encoding='utf-8')
            code = '\n'.join(line for line in src.read_text(encoding='utf-8').splitlines()
                             if not line.startswith('#include'))
            test = Path(work) / 'link.cpp'
            test.write_text(template.replace('// LINK_POLICY', code), encoding='utf-8')
            subprocess.run([*command, '-std=c++17', '-O1', '-UNDEBUG', '-Wall', '-Wextra',
                            '-Werror', '-I', ROOT, test, '-o', exe],
                           check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=15)
