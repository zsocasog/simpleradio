"""Exercise the same INI parser used by PlatformIO before compiling a sketch."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from hardware import generate_hardware, read_hardware


class WiringTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.path = self.root / "hardware.ini"
        self.path.write_bytes((ROOT / "hardware.ini").read_bytes())

    def change(self, section, key, value):
        import configparser
        config = configparser.ConfigParser(inline_comment_prefixes=("#", ";"))
        config.read(self.path, encoding="utf-8-sig")
        config[section][key] = str(value)
        with self.path.open("w", encoding="utf-8") as file:
            config.write(file)

    def test_derivation_and_rebuild(self):
        folder = self.root / "build"
        for panel, number in (("ILI9488", 1), ("ST7796", 2), ("ILI9341", 3)):
            self.change("radio", "display", panel)
            self.change("radio", "language", "eng")
            self.assertEqual(generate_hardware(self.root, folder), "en")
            header = folder / "radio_wiring.h"
            self.assertIn(f"#define DISPLAY_PROFILE {number}\n", header.read_text())
            stamp = header.stat().st_mtime_ns
            generate_hardware(self.root, folder)
            self.assertEqual(stamp, header.stat().st_mtime_ns)

    def test_boolean_switches_and_legacy_ini_files(self):
        for section, key, macro in (("radio", "touch", "HAS_TOUCH"),
                                    ("radio", "remote", "HAS_IR"),
                                    ("led", "inverted", "FRONT_RGB_INVERTED")):
            for value, expected in (("true", 1), ("FALSE", 0), ("TrUe", 1), ("false", 0),
                                    ("igen", 1), ("nem", 0), ("yes", 1), ("no", 0), (1, 1), (0, 0)):
                with self.subTest(field=key, value=value):
                    self.change(section, key, value)
                    self.assertEqual(read_hardware(self.path)[macro], expected)
            self.change(section, key, "maybe")
            with self.assertRaisesRegex(ValueError, key + r".*true / false"):
                read_hardware(self.path)
            self.change(section, key, "false")

    def test_touch_only_ignores_disabled_devices(self):
        self.change("radio", "touch", "true")
        self.change("radio", "remote", "false")
        self.change("radio", "encoders", 0)
        self.change("remote", "data", 13)
        self.change("encoder1", "a", "")
        self.change("touch", "rst", -1)
        result = read_hardware(self.path)
        self.assertEqual((result["HAS_TOUCH"], result["HAS_IR"], result["ENCODER_COUNT"]), (1, 0, 0))
        self.assertEqual(result["TOUCH_RST_PIN"], -1)

    def test_without_touch_with_two_encoders(self):
        self.change("radio", "touch", "false")
        self.change("radio", "encoders", 2)
        self.change("encoder2", "a", 13)
        self.change("encoder2", "b", 21)
        result = read_hardware(self.path)
        self.assertEqual((result["HAS_TOUCH"], result["ENCODER_COUNT"], result["ENC2_B_PIN"]), (0, 2, 21))

    def test_bad_values_and_pin_collisions_name_the_fields(self):
        self.change("radio", "touch", "true")
        original = self.path.read_bytes()
        for section, key, value, message in (
            ("touch", "sda", 11, r"GPIO11.*\[lcd\] mosi.*\[touch\] sda"),
            ("touch", "rst", 38, r"GPIO38.*\[board\].*\[touch\] rst"),
            ("lcd", "bl", 19, "GPIO19"),
            ("radio", "rotation", 2, "rotation"),
            ("radio", "touch", "maybe", "touch"),
            ("radio", "display", "typo", "display"),
            ("radio", "encoders", 2, r"\[encoder2\] a"),
            ("radio", "typo", 0, "typo"),
            ("led", "type", "neopixel", r"\[led\] data"),
        ):
            with self.subTest(field=key, value=value):
                self.path.write_bytes(original)
                self.change(section, key, value)
                with self.assertRaisesRegex(ValueError, message):
                    read_hardware(self.path)

    def test_factory_eq_curves_match_the_web_controls(self):
        lcd = (ROOT / "src/input/touch_eq.h").read_text(encoding="utf-8").split("factory[] = {")[1].split("};")[0]
        web = (ROOT / "data/ui.js").read_text(encoding="utf-8").split("const factory = [")[1].split("];")[0]
        def gains(text):
            return [list(map(int, row.split(","))) for row in re.findall(r"-?\d+(?:,-?\d+){9}", text)]
        self.assertEqual(len(gains(web)), 8)
        self.assertEqual(gains(lcd), gains(web))
