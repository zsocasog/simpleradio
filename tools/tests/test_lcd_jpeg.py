from pathlib import Path
import shutil
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]


class LcdJpegTests(unittest.TestCase):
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
        for panel, expected in (("ST7796_480X320", 0), ("ILI9488_480X320", 1), ("ILI9341_320X240", 1)):
            with self.subTest(panel=panel):
                subprocess.run([
                    compiler, "-x", "c", "-std=c11", "-fsyntax-only", "-I", gfx,
                    "-DDISPLAY_PROFILE=DISPLAY_PROFILE_" + panel, f"-DEXPECTED_PATTERN={expected}",
                    "-include", ROOT / "src/display/lcd_jpeg.h", "-"
                ], input=source, text=True, check=True)
