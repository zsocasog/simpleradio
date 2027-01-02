"""Link the radio's Wi-Fi adapters without editing framework sources."""
from pathlib import Path
import re


def supports_mdns_reply(lock):
    """Only the audited ESP-mDNS build has the private reply ABI used here."""
    component = re.search(r'^  espressif/mdns:\n((?:    .*\n)+)', lock, re.M)
    if not component:
        return False
    fields = component[1].splitlines()
    return ('    version: 1.15.1' in fields and
            '    component_hash: 2fa43caa78cc170842255bc7bf71f306bc815cae12e9496bfb12372423019ac7' in fields)


def configure(build):
    build.AppendUnique(LINKFLAGS=['-Wl,--wrap=esp_wifi_init', '-Wl,--wrap=nd6_input'])
    libs = build.PioPlatform().get_package_dir('framework-arduinoespressif32-libs')
    mcu = build.BoardConfig().get('build.mcu')
    lock = Path(libs) / mcu / 'dependencies.lock' if libs and mcu else None
    if mcu != 'esp32s3' or not lock or not lock.is_file() or not supports_mdns_reply(lock.read_text(encoding='utf-8')):
        print('SimpleRadio: using standard mDNS timing on this SDK')
        return
    def reply_object(env, node):
        return env.Object(node, CPPDEFINES=[*env.get('CPPDEFINES', []), 'SIMPLE_RADIO_MDNS_1151'])
    build.AddBuildMiddleware(reply_object, '*discovery_reply.cpp')
    build.AppendUnique(LINKFLAGS=['-Wl,--wrap=mdns_priv_create_answer_from_parsed_packet',
                                  '-Wl,--wrap=mdns_priv_if_write'])
    print('SimpleRadio: immediate replies for verified local host addresses (ESP-mDNS 1.15.1)')


if 'Import' in globals():
    Import('env')
    configure(env)
