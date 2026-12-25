"""Reads meshes for Fractalize, without a window. QuasiVol Studio runs it like this:

    blender --background --factory-startup --disable-autoexec --python read_mesh.py -- FILE --result-file OUT.txt --list
    blender ... -- FILE --result-file OUT.txt --mesh OUT.qvmesh [--object NAME]

FILE is a .blend, or anything Blender imports: FBX, Alembic, USD, Collada. Every
frame of the scene is taken with all modifiers applied, as it would be rendered.

OUT.txt gets one line: "QUASIVOL_MESH " and JSON, or "error: " and what is wrong.
The .qvmesh format is described in engine/mesh/mesh_read.cpp.
"""

import argparse
import json
import os
import struct
import sys

import bpy
import numpy as np

SOLID = {"MESH", "CURVE", "SURFACE", "FONT", "META"}
MOST_FRAMES = 20000
# Modifiers that move points but never add or remove any.
MOVING = {"ARMATURE", "CAST", "CLOTH", "CORRECTIVE_SMOOTH", "CURVE", "DISPLACE", "HOOK", "LAPLACIANDEFORM", "LAPLACIANSMOOTH", "LATTICE", "MESH_DEFORM",
          "SHRINKWRAP", "SIMPLE_DEFORM", "SMOOTH", "SOFT_BODY", "SURFACE_DEFORM", "WARP", "WAVE"}


def open_file(path):
    """Opens a .blend without running its scripts, or imports another kind of file."""
    ext = os.path.splitext(path)[1].lower()
    if ext == ".blend":
        bpy.ops.wm.open_mainfile(filepath=path, load_ui=False, use_scripts=False)
        return
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if ext == ".fbx":
        ops = bpy.ops.wm.fbx_import if hasattr(bpy.types, "WM_OT_fbx_import") else bpy.ops.import_scene.fbx
        ops(filepath=path)
    elif ext == ".abc":
        bpy.ops.wm.alembic_import(filepath=path, set_frame_range=True, as_background_job=False)
    elif ext in (".usd", ".usda", ".usdc", ".usdz"):
        bpy.ops.wm.usd_import(filepath=path, set_frame_range=True)
    elif ext == ".dae":
        if not hasattr(bpy.types, "WM_OT_collada_import"):
            raise RuntimeError("This version of Blender no longer reads Collada (.dae). Export the mesh as glTF or FBX.")
        bpy.ops.wm.collada_import(filepath=path)
    else:
        raise RuntimeError("Blender can't read this kind of file.")
    if ext in (".fbx", ".dae") and bpy.data.actions:
        ends = [a.frame_range for a in bpy.data.actions]
        scene = bpy.context.scene
        scene.frame_start = int(min(e[0] for e in ends))
        scene.frame_end = max(scene.frame_start, int(-(-max(e[1] for e in ends) // 1)))


def choices():
    return [o for o in bpy.context.scene.objects if o.type in SOLID]


def wanted(name):
    """The objects to extract: the named one, or all that can be seen."""
    if name:
        o = bpy.context.scene.objects.get(name)
        if o is None:
            raise RuntimeError(f"There is no object called “{name}” in it.")
        if o.type not in SOLID:
            raise RuntimeError(f"“{name}” isn't a mesh.")
        return [o]
    found = [o for o in choices() if not o.hide_render]
    if not found:
        raise RuntimeError("There is no mesh in it that would be rendered.")
    return found


def take(objects, maps=None):
    """Points in world space and triangles of all objects at the current frame. maps gets the UV maps."""
    graph = bpy.context.evaluated_depsgraph_get()
    points, corners, base = [], [], 0
    for o in objects:
        e = o.evaluated_get(graph)
        try:
            m = e.to_mesh()
        except RuntimeError:
            continue
        if m is None:
            continue
        m.calc_loop_triangles()
        n, k = len(m.vertices), len(m.loop_triangles)
        p, t = np.empty(n * 3, np.float32), np.empty(k * 3, np.int32)
        m.vertices.foreach_get("co", p)
        m.loop_triangles.foreach_get("vertices", t)
        w = np.array(e.matrix_world, np.float64)
        p = p.reshape(-1, 3) @ w[:3, :3].T + w[:3, 3]
        mirrored = np.linalg.det(w[:3, :3]) < 0
        if mirrored:  # keep the outside outside
            t = t.reshape(-1, 3)[:, ::-1].ravel()
        if maps is not None:
            layer, uv = m.uv_layers.active, np.zeros((k, 3, 2), np.float32)
            if layer:
                each, loops = np.empty(len(m.loops) * 2, np.float32), np.empty(k * 3, np.int32)
                layer.data.foreach_get("uv", each)
                m.loop_triangles.foreach_get("loops", loops)
                uv = each.reshape(-1, 2)[loops].reshape(k, 3, 2)
            maps.append((bool(layer), (uv[:, ::-1] if mirrored else uv).astype("<f4")))
        points.append(p.astype("<f4"))
        corners.append((t + base).astype("<u4"))
        base += n
        e.to_mesh_clear()
    if not points:
        return np.empty((0, 3), "<f4"), np.empty(0, "<u4")
    return np.concatenate(points), np.concatenate(corners)


def frames_of(scene):
    first, last = scene.frame_start, scene.frame_end
    if last - first + 1 > MOST_FRAMES:
        raise RuntimeError(f"The scene has {last - first + 1} frames; {MOST_FRAMES} is the most.")
    return list(range(first, last + 1))


def listing():
    """The objects to choose from, with their size and modifiers."""
    scene = bpy.context.scene
    items = []
    for o in choices():
        items.append({"name": o.name, "type": o.type.lower(), "hidden": o.hide_render, "modifiers": [m.type for m in getattr(o, "modifiers", [])],
                      "points": len(o.data.vertices) if o.type == "MESH" else 0})
    active = bpy.context.view_layer.objects.active
    return {"objects": items, "active": active.name if active and active.type in SOLID else "", "start": scene.frame_start, "end": scene.frame_end,
            "fps": scene.render.fps / scene.render.fps_base}


def write_guide(f, objects, frames):
    """The same objects without the modifiers that change their points. When the finished mesh is
    a different one in every frame, such as after a Boolean, this still tells how it moves."""
    scene = bpy.context.scene
    for o in objects:  # only in memory; the file is never saved
        for m in getattr(o, "modifiers", []):
            if m.type not in MOVING:
                m.show_viewport = m.show_render = False
    start, first = f.tell(), None
    for number in frames:
        scene.frame_set(number)
        p, t = take(objects)
        if first is None:
            if len(t) == 0:
                return False
            first = t
            f.write(struct.pack("<II", len(p), len(t) // 3) + t.tobytes())
            count = len(p)
        if len(p) != count or not np.array_equal(t, first):
            f.seek(start)
            f.truncate()
            return False
        f.write(p.tobytes())
    return True


def extract(out, name):
    """Writes the mesh of every frame, with modifiers applied, into one file."""
    scene = bpy.context.scene
    objects = wanted(name)
    frames = frames_of(scene)
    part = out + ".part"
    matched, moves, before, first = True, False, None, None
    most = 0
    try:
        with open(part, "wb") as f:
            f.write(b"QVMESH1\n" + struct.pack("<dII", scene.render.fps / scene.render.fps_base, len(frames), 1))
            for i, number in enumerate(frames):
                print("QUASIVOL_FRAME", i + 1, len(frames), flush=True)
                scene.frame_set(number)
                maps = [] if first is None else None
                p, t = take(objects, maps)
                if len(t) == 0:
                    raise RuntimeError(f"{'“' + name + '”' if name else 'The mesh'} has no faces at frame {number}.")
                if first is None:
                    first, flat = (p, t), maps
                same = before is not None and np.array_equal(t, before)
                matched = matched and len(p) == len(first[0]) and np.array_equal(t, first[1])
                moves = moves or not matched or not np.array_equal(p, first[0])
                f.write(struct.pack("<II", len(p), 0 if same else len(t) // 3))
                f.write(p.tobytes())
                if not same:
                    f.write(t.tobytes())
                before, most = t, max(most, len(t) // 3)
                if i == 0:
                    still = f.tell()
            if not moves:  # the other frames are the same
                f.seek(still)
                f.truncate()
            guide = not matched and write_guide(f, objects, frames)
            if any(has for has, _ in flat):
                f.write(b"UVS1" + struct.pack("<I", len(first[1]) // 3) + b"".join(uv.tobytes() for _, uv in flat))
            f.seek(16)
            f.write(struct.pack("<II", len(frames) if moves else 1, 1 if matched else 2 if guide else 0))
        os.replace(part, out)
    finally:
        if os.path.exists(part):
            os.remove(part)
    return {"frames": len(frames) if moves else 1, "matched": matched, "guided": guide, "triangles": most, "start": scene.frame_start, "objects": [o.name for o in objects]}


def main():
    """Lists the objects or extracts one, and writes the result into a file."""
    ap = argparse.ArgumentParser(prog="read_mesh")
    ap.add_argument("file")
    ap.add_argument("--result-file", required=True)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--mesh")
    ap.add_argument("--object", default="")
    a = ap.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
    try:
        open_file(a.file)
        line = "QUASIVOL_MESH " + json.dumps(listing() if a.list else extract(a.mesh, a.object), ensure_ascii=False)
    except (RuntimeError, OSError) as e:
        line = "error: " + " ".join(str(e).split())
    with open(a.result_file, "w", encoding="utf-8") as f:
        f.write(line + "\n")


main()
