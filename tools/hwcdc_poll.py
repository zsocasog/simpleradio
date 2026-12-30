"""Use the S3's latched IN-token bit instead of interrupting for every host poll."""
from pathlib import Path


def poll_tokens(source):
    # 3.3.12 has no token interrupt. Keep it usable for comparison/rollback.
    if "USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1" not in source:
        return source
    # In 3.3.13 a connected PC polls even when there is nothing to send. On
    # the S3 the raw bit latches with the IRQ masked. Consume it under the
    # driver's existing lock, retaining its open/close timing and TX logic.
    edits = (
        ("USB_SERIAL_JTAG_INTR_BUS_RESET | USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1;",
         "USB_SERIAL_JTAG_INTR_BUS_RESET;"),
        ("usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_BUS_RESET);",
         "usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_BUS_RESET | USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1);"),
        ("  now = esp_timer_get_time();\n  token_us = last_in_token_us;",
         """  now = esp_timer_get_time();
  if (usb_serial_jtag_ll_get_intraw_mask() & USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1) {
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_TOKEN_REC_IN_EP1);
    last_in_token_us = now;
  }
  token_us = last_in_token_us;"""),
    )
    for old, new in edits:
        if source.count(old) != 1:
            raise RuntimeError("Arduino HWCDC changed, review ESP32-S3 monitor detection")
        source = source.replace(old, new)
    return source


def hwcdc_object(build, node):
    path = Path(node.srcnode().get_abspath())
    if path.parts[-3:] != ("cores", "esp32", "HWCDC.cpp") or build.BoardConfig().get("build.mcu") != "esp32s3":
        return node
    source = path.read_text(encoding="utf-8")
    patched = poll_tokens(source)
    if patched == source:
        return node
    # Only this project's object changes. Other projects share the untouched core.
    local = Path(build.subst("$BUILD_DIR")) / "usb" / path.name
    local.parent.mkdir(exist_ok=True, parents=True)
    if not local.exists() or local.read_text(encoding="utf-8") != patched:
        local.write_text(patched, encoding="utf-8")
    print("SimpleRadio USB: sampled S3 monitor presence, RX/TX interrupts retained")
    return build.Object(str(local), CPPPATH=[str(path.parent), *build.get("CPPPATH", [])])


if "Import" in globals():
    Import("env")
    env.AddBuildMiddleware(hwcdc_object, "*HWCDC.cpp")
