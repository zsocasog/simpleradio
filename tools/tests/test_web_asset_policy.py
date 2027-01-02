"""Compile the production Accept-Encoding and WebUI cache rules for the S3."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


class WebAssetPolicyTests(unittest.TestCase):
    def test_hot_assets_keep_borrowed_bytes_and_bound_memory(self):
        root = Path(__file__).resolve().parents[2]
        compiler = shutil.which('g++') or shutil.which('clang++')
        zig = root / '.pio/tests/host-tools/ziglang/zig.exe'
        if not compiler and not zig.is_file():
            self.skipTest("Host C++ compiler required")
        command = [compiler] if compiler else [str(zig), 'c++']
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / ('cache.exe' if os.name == 'nt' else 'cache')
            source = Path(work) / 'cache.cpp'
            source.write_text(r'''
                #include "src/web/web_asset_cache.h"
                #include <cassert>
                int main() {
                    static WebAssetCache cache;
                    static uint8_t bytes[WebAssetCache::Capacity] = {1,2,3};
                    assert(!cache.find("/ui.js"));
                    cache.remember("/ui.js", bytes, 3, "v1");
                    const auto* first = cache.find("/ui.js");
                    bytes[0] = 4;
                    cache.remember("/ui.js", bytes, 3, "v2");
                    cache.remember("/too-large", bytes, sizeof(bytes), "v3");
                    cache.remember("/bad-tag", bytes, 1, "12345678901234567890123456789012");
                    assert(!cache.find("/too-large") && !cache.find("/bad-tag"));
                    cache.remember("/ui.css", bytes, sizeof(bytes) - 3, "v4");
                    assert(cache.find("/ui.css")->bytes[0] == 4);
                    cache.remember("/full", bytes, 1, "v5");
                    assert(!cache.find("/full") && cache.find("/ui.js") == first);
                    assert(first->size == 3 && first->bytes[0] == 1 && !std::strcmp(first->tag, "v1"));
                }
            ''', encoding='utf-8')
            subprocess.run([*command, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-I', root, source, '-o', exe], check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=15)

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
