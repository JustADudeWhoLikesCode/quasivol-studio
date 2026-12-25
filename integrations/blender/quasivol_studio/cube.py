"""Reads the position, rotation and scale of a cube, also when it moves.

The scale is relative to Blender's standard cube of 2 m, so a cube that was resized in Edit Mode,
or had its scale applied, still gives its real size.
"""

import math
import os

import bpy
from mathutils import Euler, Matrix, Vector

MAX_FRAMES = 20000


def is_cube(obj):
    return obj.type == "MESH" and len(obj.data.vertices) == 8 and len(obj.data.polygons) == 6


def choose(meshes, active, name):
    """The cube to read: the named one, the active one or one that looks like it."""
    if name:
        for o in meshes:
            if o.name == name:
                return o
        raise RuntimeError(f"there is no mesh object named {name} in this file")
    cubes = [o for o in meshes if is_cube(o)] or meshes
    if active in cubes:
        return active
    named = [o for o in cubes if "cube" in o.name.lower()]
    return (named or cubes)[0]


def moves(obj):
    """Could this object be somewhere else on another frame?"""
    while obj:
        a = obj.animation_data
        if (a and (a.action or a.drivers or a.nla_tracks)) or obj.constraints or obj.rigid_body:
            return True
        obj = obj.parent
    return False


def local_box(obj):
    """Center and size of the mesh in the object's own axes, and whether it is a straight box."""
    co = [v.co for v in obj.data.vertices]
    if not co:
        return Vector((0, 0, 0)), Vector((2, 2, 2)), True
    lo = Vector([min(c[a] for c in co) for a in range(3)])
    hi = Vector([max(c[a] for c in co) for a in range(3)])
    eps = max(hi - lo) * 1e-3
    straight = all(min(abs(c[a] - lo[a]), abs(c[a] - hi[a])) <= eps for c in co for a in range(3))
    size = hi - lo
    return (lo + hi) / 2, Vector([s if s > 1e-9 else 2.0 for s in size]), straight


def transform(obj, depsgraph, center, size, near):
    """World position of the cube's center, XYZ rotation (radians) and scale, on the current frame."""
    e = obj.evaluated_get(depsgraph)
    m = e.matrix_world
    # The numbers in Blender's sidebar when they say it all; otherwise (parents, constraints) worked out.
    raw = Matrix.LocRotScale(e.location, e.rotation_euler, e.scale) if e.rotation_mode == "XYZ" else None
    if raw and all(abs(raw[i][j] - m[i][j]) < 1e-5 * (1 + abs(m[i][j])) for i in range(4) for j in range(4)):
        rot, scale = e.rotation_euler.copy(), e.scale.copy()
    else:
        _, q, scale = m.decompose()
        rot = q.to_euler("XYZ", near) if near else q.to_euler("XYZ")
    return m @ center, rot, Vector([s * d / 2 for s, d in zip(scale, size)])


def tidy(values, digits=6):
    return [round(float(v), digits) + 0.0 for v in values]


def placement(scene, obj):
    """What a QuasiVol .config file says about a cube, and notes for the user."""
    center, size, straight = local_box(obj)
    notes = []
    if not is_cube(obj):
        notes.append(f"{obj.name} isn't a plain cube, so the box around it was used")
    elif not straight:
        notes.append(f"the rotation of {obj.name} was applied (Ctrl+A) in Blender, so it can't be read; "
                     "rotate the object without applying it")
    dg = bpy.context.evaluated_depsgraph_get
    loc, rot, scale = transform(obj, dg(), center, size, None)
    first, last, now = scene.frame_start, scene.frame_end, scene.frame_current
    keys = []
    if moves(obj) and last > first:
        if last - first >= MAX_FRAMES:
            raise RuntimeError(f"the scene is {last - first + 1} frames long; {MAX_FRAMES} is the most that can be read")
        near = None
        for f in range(first, last + 1):
            scene.frame_set(f)
            l, r, s = transform(obj, dg(), center, size, near)
            near = Euler(r)
            keys.append({"frame": f, "location": tidy(l), "rotation": tidy((math.degrees(a) for a in r), 4), "scale": tidy(s)})
        scene.frame_set(now)
        a = keys[0]
        if all(abs(x - y) < 1e-5 for k in keys for p in ("location", "rotation", "scale") for x, y in zip(k[p], a[p])):
            keys = []
        else:
            loc, rot, scale = a["location"], [math.radians(x) for x in a["rotation"]], a["scale"]
    p = {"object": obj.name, "location": tidy(loc), "rotation": tidy((math.degrees(a) for a in rot), 4), "scale": tidy(scale),
         "first": first, "last": last, "fps": round(scene.render.fps / scene.render.fps_base, 3)}
    if keys:
        p["keys"] = keys
    return p, notes


def read(path, name=None):
    """Reads a cube from another .blend file. Only for a Blender without a scene of its own: it empties it."""
    path = os.path.abspath(os.path.expanduser(path))
    if not os.path.isfile(path):
        raise RuntimeError(f"there is no file {path}")
    # Copies the scenes into this empty Blender instead of opening the file: opening it would read
    # every volume in the scene from disk, which takes minutes and many GB for a big one.
    bpy.ops.wm.read_factory_settings(use_empty=True)
    try:
        with bpy.data.libraries.load(path, link=False) as (there, here):
            here.scenes = there.scenes
        scenes = [s for s in here.scenes if s]
    except (RuntimeError, OSError) as e:
        raise RuntimeError("Blender can't open this file: " + " ".join(str(e).split())) from None
    for v in list(bpy.data.volumes):
        bpy.data.volumes.remove(v)
    found = [(s, [o for o in s.objects if o.type == "MESH"]) for s in scenes]
    found = [(s, m) for s, m in found if m]
    if not found:
        raise RuntimeError("there is no cube in this file. Add one with Add > Mesh > Cube and save it")
    # With several scenes: the one holding the object asked for, else the first with a cube.
    scene, meshes = next((x for x in found if any(o.name == name if name else is_cube(o) for o in x[1])), found[0])
    bpy.context.window.scene = scene
    obj = choose(meshes, scene.view_layers[0].objects.active, name)
    p, notes = placement(scene, obj)
    p["file"] = path
    names = [o.name for o in sorted(meshes, key=lambda o: (not is_cube(o), o.name))]
    return {"placement": p, "objects": names[:200], "notes": notes}
