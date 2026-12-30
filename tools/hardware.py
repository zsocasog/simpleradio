"""Turn the user's wiring into private, per-environment compiler inputs."""
import configparser
import re
from pathlib import Path


def read_hardware(path):
    source = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=("#", ";"))
    try:
        source.read_string(Path(path).read_text(encoding="utf-8-sig"))
    except (OSError, configparser.Error) as exc:
        raise ValueError(f"hardware.ini – {exc}") from exc

    fields = {(s, k) for s in source for k in source[s]}
    defines, used = {}, {}

    def field(section, key, required=True):
        if (section, key) not in fields:
            if required:
                raise ValueError(f"hardware.ini – hiányzó beállítás: [{section}] {key}")
            return ""
        fields.remove((section, key))
        return source[section][key].strip()

    def choice(section, key, options):
        val = field(section, key).lower()
        if val not in options:
            raise ValueError(f"hardware.ini – [{section}] {key} = {val!r}, választható: {', '.join(options)}")
        return options[val]

    def switch(section, key):
        val = field(section, key).lower()
        # Older hardware.ini files remain usable without rewriting anyone's wiring.
        if val in ("true", "igen", "yes", "1"):
            return 1
        if val in ("false", "nem", "no", "0"):
            return 0
        raise ValueError(f"hardware.ini – [{section}] {key} = {val!r}, true / false")

    def pin(section, key, name, active=True, optional=False, output=True):
        value = field(section, key, active and not optional)
        if not value and (optional or not active):
            value = "-1"
        label = f"[{section}] {key}"
        gpio = int(value) if re.fullmatch(r"-?\d{1,2}", value) else -2
        if not (-1 <= gpio <= 48) or (active and gpio < 0 and not optional):
            raise ValueError(f"hardware.ini – {label}: adj meg egy érvényes GPIO-számot ({value!r})")
        if active and gpio >= 0:
            if gpio in used:
                raise ValueError(f"hardware.ini – GPIO{gpio} ütközés: {used[gpio]} és {label}")
            if gpio in (19, 20) or 22 <= gpio <= 37 or (gpio == 46 and output):
                raise ValueError(f"hardware.ini – {label}: GPIO{gpio} nem használható itt (ESP32-S3 N16R8, USB)")
            if section == "led" and gpio in (0, 3, 5, 6, 7, 43, 44, 45):
                raise ValueError(f"hardware.ini – {label}: GPIO{gpio} nem választható az előlapi LED-hez")
            used[gpio] = label
        defines[name] = gpio

    lang = field("radio", "language")
    if not re.fullmatch(r"[a-z]{2,3}(?:[-_][a-zA-Z0-9]+)*", lang):
        raise ValueError("hardware.ini – [radio] language: adj meg nyelvkódot, pl. hu vagy en")
    defines["UI_LANGUAGE"] = "en" if lang == "eng" else lang
    defines["DISPLAY_PROFILE"] = choice("radio", "display", {"ili9488": 1, "st7796": 2, "st7796s": 2, "ili9341": 3})
    defines["DISPLAY_ROTATION"] = choice("radio", "rotation", {"1": 1, "3": 3})
    touch = defines["HAS_TOUCH"] = switch("radio", "touch")
    remote = defines["HAS_IR"] = switch("radio", "remote")
    count = defines["ENCODER_COUNT"] = choice("radio", "encoders", {"0": 0, "1": 1, "2": 2})
    pin("board", "rgb", "BOARD_RGB_LED_PIN", optional=True)
    pin("board", "rgb_alt", "BOARD_RGB_LED_ALT_PIN", optional=True)
    for key in ("mosi", "sclk", "cs", "dc", "rst", "bl"):
        pin("lcd", key, f"TFT_{key.upper()}_PIN", optional=key in ("cs", "rst", "bl"))
    for key in ("bclk", "lrc", "dout"):
        pin("audio", key, f"I2S_{key.upper()}_PIN")
    for key in ("sda", "scl", "rst"):
        pin("touch", key, f"TOUCH_{key.upper()}_PIN", touch, optional=key == "rst")
    defines["TOUCH_OFFSET_ROTATION"] = (
        choice("touch", "offset", {str(i): i for i in range(8)}) if touch or ("touch", "offset") in fields else 0
    )
    pin("remote", "data", "IR_PIN_HW", remote, output=False)
    for index in (1, 2):
        for key in ("a", "b", "sw"):
            pin(f"encoder{index}", key, f"ENC{index}_{key.upper()}_PIN", index <= count, key == "sw", output=False)
    led = defines["FRONT_RGB_LED_TYPE"] = choice("led", "type", {"none": 0, "pwm": 1, "neopixel": 2})
    pin("led", "data", "FRONT_RGB_DATA_PIN", led == 2)
    for key in ("red", "green", "blue"):
        pin("led", key, f"FRONT_RGB_{key[0].upper()}_PIN", led == 1)
    defines["FRONT_RGB_INVERTED"] = switch("led", "inverted")
    if fields:
        section, key = sorted(fields)[0]
        raise ValueError(f"hardware.ini – ismeretlen beállítás: [{section}] {key}")
    return defines


def generate_hardware(root, folder):
    defines = read_hardware(Path(root) / "hardware.ini")
    target = Path(folder) / "radio_wiring.h"
    text = "#pragma once\n// Generated from hardware.ini\n"
    for name, value in defines.items():
        text += f"#ifndef {name}\n#define {name} {value}\n#endif\n"
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or target.read_text(encoding="utf-8") != text:
        target.write_text(text, encoding="utf-8")
    return defines["UI_LANGUAGE"]
