from pathlib import Path
import shutil
import sys

Import("env")

PROJECT_DIR = Path(env.subst("$PROJECT_DIR"))
DATA_DIR = PROJECT_DIR / "data"
I18N_DIR = DATA_DIR / "i18n"
TARGET_PATH = DATA_DIR / "i18n.js"
BUILD_INFO_PATH = DATA_DIR / "build-info.json"
sys.path.insert(0, str(PROJECT_DIR / "tools"))
from project_versions import generate_web_metadata
from language_packs import generate_languages
from web_assets import prepare_web_assets
from hardware import generate_hardware


def selected_language():
    for define in env.ParseFlags(env.get("BUILD_FLAGS", [])).get("CPPDEFINES", []):
        if isinstance(define, (list, tuple)) and len(define) == 2 and define[0] == "UI_LANGUAGE":
            return {"eng": "en"}.get(define[1], define[1])
    return default_language


generated = Path(env.subst("$BUILD_DIR")) / "languages"
default_language = generate_hardware(PROJECT_DIR, generated)
lang = selected_language()
generate_languages(PROJECT_DIR, generated, lang)
env.Append(CPPPATH=[str(generated)])
source_path = I18N_DIR / f"{lang}.js"

if not source_path.exists():
    raise RuntimeError(
        f"Missing web UI language file: {source_path}. "
        "Copy data/i18n/template.js to that name and translate it."
    )

shutil.copyfile(source_path, TARGET_PATH)
print(f"SimpleRadio language: {lang} -> {TARGET_PATH.relative_to(PROJECT_DIR)}")


versions, revision = generate_web_metadata(PROJECT_DIR)
print(f"SimpleRadio WebUI manifest: {BUILD_INFO_PATH.relative_to(PROJECT_DIR)}")
print(f"SimpleRadio {versions['APP_VERSION']}, assets={revision}")
count, plain, compressed = prepare_web_assets(DATA_DIR)
print(f"SimpleRadio WebUI precompressed on PC: {count} assets, {plain} -> {compressed} bytes")
