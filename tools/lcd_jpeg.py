"""Use the panel's JPEG settings for LovyanGFX's decoder only."""
from pathlib import Path

Import("env")


def lcd_jpeg(build, node):
    source = Path(node.srcnode().get_abspath())
    if source.parts[-4:] != ("src", "lgfx", "utility", "lgfx_tjpgd.c"):
        return node
    header = Path(build.subst("$PROJECT_SRC_DIR")) / "display" / "lcd_jpeg.h"
    obj = build.Object(node, CFLAGS=[*build.get("CFLAGS", []), "-include", str(header)])
    build.Depends(obj, [str(header), str(header.parent.parent / "config" / "hardware_config.h")])
    return obj


env.AddBuildMiddleware(lcd_jpeg, "*lgfx_tjpgd.c")
