import sys
import tempfile
import unittest
from pathlib import Path
from shutil import copyfile

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from language_packs import generate_languages, language_packs


class LanguagePacksTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.lang = self.root / "data/i18n"
        self.lang.mkdir(parents=True)
        for name in ("template.js", "hu.js"):
            copyfile(TOOLS.parent / "data/i18n" / name, self.lang / name)
        self.template = (self.lang / "template.js").read_text(encoding="utf-8")
        self.output = self.root / "build"

    def test_one_new_file_adds_web_and_firmware_language(self):
        path = self.lang / "de.js"
        path.write_text(self.template.replace('"xx"', '"de"')
                        .replace('"Native language name"', '"Deutsch"')
                        .replace('"VOLUME_TITLE": "Volume"', '"VOLUME_TITLE": "Lautstärke"'),
                        encoding="utf-8")
        self.assertEqual(list(language_packs(self.root)), ["de", "hu"])
        generate_languages(self.root, self.output, "hu")
        registry = self.output / "radio_language_packs.inc"
        result = registry.read_text(encoding="utf-8")
        for expected in ('"/i18n/de.js"', '"Deutsch"', '"Lautstärke"', "defaultIndex = 1"):
            self.assertIn(expected, result)
        path.unlink()
        generate_languages(self.root, self.output, "hu")
        self.assertNotIn('"/i18n/de.js"', registry.read_text(encoding="utf-8"))
        self.assertEqual(list(language_packs(self.root)), ["hu"])

    def test_code_must_match_filename(self):
        (self.lang / "de.js").write_text(self.template, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "de.js"):
            language_packs(self.root)

    def test_incomplete_display_translation_identifies_file(self):
        (self.lang / "de.js").write_text(self.template.replace('"xx"', '"de"')
                                         .replace('"VOLUME_TITLE"', '"WRONG_KEY"'), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "de.js"):
            language_packs(self.root)

    def test_existing_translation_gets_defaults_for_new_touch_controls(self):
        old = '\n'.join(line for line in self.template.splitlines() if '"TOUCH_' not in line)
        (self.lang / "de.js").write_text(old.replace('"xx"', '"de"'), encoding='utf-8')
        self.assertEqual(language_packs(self.root)['de']['strings']['TOUCH_BACK'], 'Back')


if __name__ == "__main__":
    unittest.main()
