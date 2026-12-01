#!/usr/bin/env python3
"""Compile the real firmware with host I/O stubs; leave no generated files behind."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
with tempfile.TemporaryDirectory(prefix="mini-skidi-test-") as scratch:
    scratch = Path(scratch)
    (scratch / "lwip").mkdir()
    (scratch / "driver").mkdir()
    for name in ("esp_system.h", "esp_attr.h", "esp_heap_caps.h", "lwip/sockets.h", "driver/gpio.h", "Arduino.h", "ArduinoOTA.h", "NetworkClient.h", "WiFi.h", "esp_arduino_version.h"):
        (scratch / name).write_text('#include "platform_stubs.hpp"\n')
    executable = scratch / "smoke_test"
    for mode_flags in ([], ["-DMINI_SKIDI_BLE_CONSOLE"]):
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer", *mode_flags,
            "-I", str(scratch), "-I", str(root / "test"), "-I", str(root / "include"),
            str(root / "test" / "smoke_test.cpp"), "-o", str(executable),
        ], check=True)
        subprocess.run([str(executable)], check=True)
