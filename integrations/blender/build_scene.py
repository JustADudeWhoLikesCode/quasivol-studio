"""Makes a .blend file from a QuasiVol scene, without a window. QuasiVol Studio runs it like this:

    blender --background --factory-startup --python build_scene.py -- SCENE.json OUT.blend

No volume is loaded, so this takes a second however large the files are.
"""

import json
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "quasivol_studio"))

import bpy  # noqa: E402
import build  # noqa: E402


def main():
    """Reads the scene the app wrote, builds it in an empty file and saves that."""
    source, out = sys.argv[sys.argv.index("--") + 1:][:2]
    with open(source, encoding="utf-8") as f:
        data = json.load(f)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    for note in build.build(scene, data["scene"], frame=data.get("frame"), beside=os.path.dirname(out)):
        print("note: " + note)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    # Not saved the usual way: that would load the volumes to measure them. This writes the scene
    # and everything it uses; Blender opens it with its usual window layout.
    bpy.data.libraries.write(out, {scene}, path_remap="NONE", compress=False)
    print("saved " + out)


try:
    main()
except (RuntimeError, OSError, ValueError, KeyError) as e:
    print(f"error: {e}")
    sys.exit(1)
