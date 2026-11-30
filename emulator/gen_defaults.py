#!/usr/bin/env python3
"""Copies settings_defaults() out of main/settings.c (which needs NVS) into defaults.c."""
import re, sys
src = open(sys.argv[1]).read()
i = src.index("void settings_defaults(clock_settings_t *o)")
j = src.index("\n}\n", i) + 3
# helper functions settings_defaults() uses
helpers = ""
m = re.search(r"static void kt_defaults\(clock_settings_t \*o\)\n\{.*?\n\}\n", src, re.S)
if m: helpers = m.group(0)
open(sys.argv[2], "w").write('#include <string.h>\n#include "settings.h"\n'
    '#define DEFAULT_WIFI_SSID "MyWiFi"\n#define DEFAULT_WIFI_PASS ""\n#define V8_MARK 0xA8\n'
    + helpers + src[i:j])
