from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest
import sys
from unittest.mock import Mock


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from hardware import generate_hardware


class LcdJpegTests(unittest.TestCase):
    def test_jpeg_pool_is_external_and_build_leaves_vendor_files_intact(self):
        source = ROOT / ".pio/libdeps/esp32-s3-devkitc1-n16r8/LovyanGFX/src/lgfx/v1/LGFXBase.cpp"
        script = runpy.run_path(str(ROOT / "tools/lcd_jpeg.py"),
                                init_globals={"Import": lambda *_: None, "env": Mock()})
        original = source.read_bytes()
        build, node = Mock(), Mock()
        node.srcnode.return_value.get_abspath.return_value = str(source)
        build.get.return_value = []
        with tempfile.TemporaryDirectory() as folder:
            build.subst.return_value = folder
            script["jpeg_workspace"](build, node)
            generated = Path(build.Object.call_args.args[0]).read_text(encoding="utf-8")
            self.assertNotIn("malloc(sz_pool)", generated)
            self.assertEqual(generated.count("heap_caps_malloc(sz_pool, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)"), 1)
            self.assertEqual(original, source.read_bytes())

    def test_jpeg_pattern_by_panel(self):
        compiler = shutil.which("xtensa-esp32s3-elf-gcc")
        if not compiler:
            folder = Path.home() / ".platformio/packages/toolchain-xtensa-esp-elf/bin"
            compiler = next(folder.glob("xtensa-esp32s3-elf-gcc.exe"), None)
        if not compiler:
            self.skipTest("PlatformIO ESP32-S3 compiler unavailable")
        gfx = ROOT / ".pio/libdeps/esp32-s3-devkitc1-n16r8/LovyanGFX/src"
        # Re-include the vendor header as the decoder does after -include.
        # A plain -DJD_BAYER=0 would be undone by this header.
        source = """
            #include <lgfx/utility/lgfx_tjpgd.h>
            _Static_assert(JD_BAYER == EXPECTED_PATTERN, "unexpected dither");
            _Static_assert(JD_FORMAT == 0 && JD_USE_SCALE, "JPEG format changed");
        """
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        generate_hardware(ROOT, folder.name)
        for panel, expected in (("ST7796_480X320", 0), ("ILI9488_480X320", 1), ("ILI9341_320X240", 1)):
            with self.subTest(panel=panel):
                subprocess.run([
                    compiler, "-x", "c", "-std=c11", "-fsyntax-only", "-I", gfx, "-I", folder.name,
                    "-DDISPLAY_PROFILE=DISPLAY_PROFILE_" + panel, f"-DEXPECTED_PATTERN={expected}",
                    "-include", ROOT / "src/display/lcd_jpeg.h", "-"
                ], input=source, text=True, check=True)
