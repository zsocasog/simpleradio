"""Compile the production Accept-Encoding and WebUI cache rules for the S3."""
from pathlib import Path
import shutil
import subprocess
import unittest


class WebAssetPolicyTests(unittest.TestCase):
    def test_asset_negotiation(self):
        compiler = shutil.which('xtensa-esp32s3-elf-g++')
        if not compiler:
            self.skipTest("Project ESP32-S3 compiler unavailable")
        code = r'''
            #include "src/web/web_asset_policy.h"
            using namespace WebAssetPolicy;
            static_assert(acceptsGzip("gzip, deflate, br"));
            static_assert(acceptsGzip("br, GZip ; Q = 0.001"));
            static_assert(acceptsGzip("*;q=1.000"));
            static_assert(acceptsGzip("*;q=0, gzip"));
            static_assert(!acceptsGzip("gzip;q=0, *"));
            static_assert(!acceptsGzip("*, gzip; q=0.000"));
            static_assert(!acceptsGzip("br, deflate"));
            static_assert(!acceptsGzip(""));
            static_assert(!acceptsGzip("notgzip, gzipped"));
            static_assert(!acceptsGzip("gzip;q=1.5"));
            static_assert(!acceptsGzip("gzip;q=abc"));
            static_assert(hasCompanion("/app.js") && hasCompanion("/ui.css"));
            static_assert(!hasCompanion("/index.html") && !hasCompanion("/state.json"));
            static_assert(!hasCompanion("/i18n/en.js") && !hasCompanion("/logos/user.js"));
            static_assert(cacheByRevision("/ui.css", "abcd01234567"));
            static_assert(!cacheByRevision("/i18n.js", "abcd01234567"));
            static_assert(!cacheByRevision("/i18n/en.js", "abcd01234567"));
            static_assert(!cacheByRevision("/ui.css", ""));
            static_assert(!cacheByRevision("/ui.css", "123456789xyz"));
            static_assert(!cacheByRevision("/index.html", "abcd01234567"));
        '''
        result = subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                                 '-x', 'c++', '-fsyntax-only', '-'],
                                input=code, cwd=Path(__file__).resolve().parents[2],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
