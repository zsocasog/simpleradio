"""Keep LovyanGFX's JPEG workspace in PSRAM and use panel-specific dithering."""
from pathlib import Path

Import("env")


def lcd_jpeg(build, node):
    source = Path(node.srcnode().get_abspath())
    if source.parts[-4:] != ("src", "lgfx", "utility", "lgfx_tjpgd.c"):
        return node
    header = Path(build.subst("$PROJECT_SRC_DIR")) / "display" / "lcd_jpeg.h"
    obj = build.Object(node, CFLAGS=[*build.get("CFLAGS", []), "-include", str(header)])
    wiring = Path(build.subst("$BUILD_DIR")) / "languages" / "radio_wiring.h"
    build.Depends(obj, [str(header), str(header.parent.parent / "config" / "hardware_config.h"), str(wiring)])
    return obj


env.AddBuildMiddleware(lcd_jpeg, "*lgfx_tjpgd.c")


def jpeg_workspace(build, node):
    source = Path(node.srcnode().get_abspath())
    if source.parts[-4:] != ("src", "lgfx", "v1", "LGFXBase.cpp"):
        return node
    # Keep upstream files untouched. Only draw_jpg's work pool changes. It is
    # freed by the original free(pool) on both success and failure on ESP32.
    original = source.read_text(encoding="utf-8")
    allocation = "uint8_t *pool = (uint8_t*)malloc(sz_pool);"
    if original.count(allocation) != 1 or "constexpr uint16_t sz_pool = 3900;" not in original:
        raise RuntimeError("Review LovyanGFX JPEG allocation and AlbumArtPolicy before upgrading")
    patched = "#include <esp_heap_caps.h>\n" + original.replace(
        allocation, "uint8_t *pool = (uint8_t*)heap_caps_malloc(sz_pool, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);")
    generated = Path(build.subst("$BUILD_DIR")) / "jpeg" / source.name
    generated.parent.mkdir(parents=True, exist_ok=True)
    if not generated.exists() or generated.read_text(encoding="utf-8") != patched:
        generated.write_text(patched, encoding="utf-8")
    return build.Object(str(generated), CPPPATH=[str(source.parent), *build.get("CPPPATH", [])])


env.AddBuildMiddleware(jpeg_workspace, "*LGFXBase.cpp")
