# Injected by PlatformIO's SCons runtime; Pylance analyzes this file outside SCons.
Import("env")  # pyright: ignore[reportUndefinedVariable]
from pathlib import Path
import gzip

root = Path(env["PROJECT_DIR"])  # pyright: ignore[reportUndefinedVariable]
source = root / "web" / "index.html"
target = root / "src" / "network" / "web_assets.h"
data = gzip.compress(source.read_bytes(), compresslevel=9, mtime=0)
rows = [", ".join(f"0x{b:02X}" for b in data[i:i+16]) for i in range(0, len(data), 16)]
body = ",\n  ".join(rows)
target.write_text(
    "#pragma once\n#include <Arduino.h>\n\n"
    f"static const uint8_t INDEX_HTML_GZ[] PROGMEM = {{\n  {body}\n}};\n"
    f"static const size_t INDEX_HTML_GZ_LEN = {len(data)};\n",
    encoding="ascii",
)
