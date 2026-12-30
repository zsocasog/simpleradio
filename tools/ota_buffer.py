"""Keep the Arduino OTA sector in internal RAM for this S3 build only."""
from pathlib import Path


def internal_sector(source):
    # SimpleRadio directs ordinary allocations >512 bytes to PSRAM. Update's
    # 4 KiB scratch sector should not share that policy with TCP buffers.
    edits = (
        ("_buffer = new (std::nothrow) uint8_t[SPI_FLASH_SEC_SIZE];",
         "_buffer = static_cast<uint8_t *>(heap_caps_malloc(SPI_FLASH_SEC_SIZE, "
         "MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));"),
        ("delete[] _buffer;", "heap_caps_free(_buffer);"),
    )
    for old, new in edits:
        if source.count(old) != 1:
            raise RuntimeError("Arduino Update changed, review OTA buffer ownership")
        source = source.replace(old, new)
    return '#include <esp_heap_caps.h>\n' + source


def updater_object(build, node):
    path = Path(node.srcnode().get_abspath())
    if path.parts[-3:] != ("Update", "src", "Updater.cpp") or build.BoardConfig().get("build.mcu") != "esp32s3":
        return node
    patched = internal_sector(path.read_text(encoding="utf-8"))
    local = Path(build.subst("$BUILD_DIR")) / "ota" / path.name
    local.parent.mkdir(exist_ok=True, parents=True)
    if not local.exists() or local.read_text(encoding="utf-8") != patched:
        local.write_text(patched, encoding="utf-8")
    print("SimpleRadio OTA: internal flash sector buffer")
    return build.Object(str(local), CPPPATH=[str(path.parent), *build.get("CPPPATH", [])])


if "Import" in globals():
    Import("env")
    env.AddBuildMiddleware(updater_object, "*Updater.cpp")
