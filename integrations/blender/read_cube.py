"""Reads a cube from a .blend file, without a window. QuasiVol Studio runs it like this:

    blender --background --factory-startup --python read_cube.py -- FILE.blend --result-file OUT.txt [--object NAME]

OUT.txt gets one line: "QUASIVOL_CUBE " and JSON, or "error: " and what is wrong.
"""

import argparse
import json
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "quasivol_studio"))

import cube  # noqa: E402


def main():
    """Writes what was found, or the error, into the result file."""
    ap = argparse.ArgumentParser(prog="read_cube")
    ap.add_argument("blend")
    ap.add_argument("--object")
    ap.add_argument("--result-file", required=True)
    a = ap.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
    try:
        line = "QUASIVOL_CUBE " + json.dumps(cube.read(a.blend, a.object), ensure_ascii=False)
    except (RuntimeError, OSError) as e:
        line = f"error: {e}"
    with open(a.result_file, "w", encoding="utf-8") as f:
        f.write(line + "\n")


main()
