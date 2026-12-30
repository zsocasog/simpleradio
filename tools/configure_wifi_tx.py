"""Link the radio's Wi-Fi adapters without editing framework sources."""
Import('env')
env.AppendUnique(LINKFLAGS=['-Wl,--wrap=esp_wifi_init', '-Wl,--wrap=nd6_input'])
