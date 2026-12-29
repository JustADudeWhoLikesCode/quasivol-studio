# SPDX-License-Identifier: MIT
"""QuasiVol Studio for Maya: opens .quasi projects with Arnold, and writes a cube as a .config file.

Load this file in a Python tab of the Script Editor and run it. It adds a "QuasiVol" menu:

    Import project...          the volumes, lights and camera of a .quasi file
    Add a placement cube       a cube that stands for the fractal: turn, move, scale and animate it
    Save the cube...           writes the selected cube for QuasiVol Studio (File > Read a cube)

The volumes need Arnold (MtoA), which comes with Maya. QuasiVol Studio uses Z as the up axis;
everything is put into a group that turns it upright when Maya uses Y.
"""

import json
import math
import os
import re
import shutil
import zipfile

try:
    import maya.cmds as cmds
except ImportError:
    cmds = None  # read outside of Maya, by read_cube_ma.py

RATES = {"game": 15, "film": 24, "pal": 25, "ntsc": 30, "show": 48, "palf": 50, "ntscf": 60}
NUMBER = re.compile(r"^(.*?)(\d+)\.vdb$", re.IGNORECASE)


# ---------------------------------------------------------------- matrices (columns are the axes)
def multiply(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def matrix(rows3, position=(0, 0, 0)):
    return [[*rows3[i], position[i]] for i in range(3)] + [[0, 0, 0, 1]]


Y_TO_Z = matrix([[1, 0, 0], [0, 0, -1], [0, 1, 0]])
Z_TO_Y = matrix([[1, 0, 0], [0, 0, 1], [0, -1, 0]])


def decompose(m, near=None):
    """Position, rotation in degrees (XYZ order) and scale; the angles stay close to `near`."""
    scale = [math.sqrt(sum(m[i][j] ** 2 for i in range(3))) or 1e-12 for j in range(3)]
    r = [[m[i][j] / scale[j] for j in range(3)] for i in range(3)]
    if (r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0])) < 0:
        scale[0] = -scale[0]
        for i in range(3):
            r[i][0] = -r[i][0]
    c = math.hypot(r[0][0], r[1][0])
    y = math.atan2(-r[2][0], c)
    if c > 1e-6:
        first = [math.atan2(r[2][1], r[2][2]), y, math.atan2(r[1][0], r[0][0])]
    else:
        first = [math.atan2(-r[1][2], r[1][1]), y, 0.0]
    if near is None:
        best = first
    else:
        best = None
        for e in (first, [first[0] + math.pi, math.pi - first[1], first[2] + math.pi]):
            e = [a + 2 * math.pi * round((math.radians(n) - a) / (2 * math.pi)) for a, n in zip(e, near)]
            if best is None or sum(abs(a - math.radians(n)) for a, n in zip(e, near)) < sum(abs(a - math.radians(n)) for a, n in zip(best, near)):
                best = e
    return [m[i][3] for i in range(3)], [math.degrees(a) for a in best], scale


def tidy(values, digits=6):
    return [round(float(v), digits) + 0.0 for v in values]


def cube_placement(world, center, size, y_up, near=None):
    """Position, rotation and scale of a cube for QuasiVol Studio, from its world matrix."""
    middle = [sum(world[i][j] * center[j] for j in range(3)) + world[i][3] for i in range(3)]
    m = [row[:] for row in world]
    for i in range(3):
        m[i][3] = middle[i]
        for j in range(3):
            m[i][j] *= size[j] / 2.0  # relative to a cube of 2 units, as in Blender
    if y_up:
        m = multiply(multiply(Y_TO_Z, m), Z_TO_Y)
    return decompose(m, near)


def placement(name, first, last, fps, at):
    """The "placement" of a .config file. at(frame, near) gives position, rotation and scale."""
    keys, near = [], None
    for f in range(first, last + 1):
        l, near, s = at(f, near)
        keys.append({"frame": f, "location": tidy(l), "rotation": tidy(near, 4), "scale": tidy(s)})
    a = keys[0]
    p = {"object": name, "location": a["location"], "rotation": a["rotation"], "scale": a["scale"], "first": first, "last": last, "fps": fps}
    if any(abs(x - y) > 1e-5 for k in keys for n in ("location", "rotation", "scale") for x, y in zip(k[n], a[n])):
        p["keys"] = keys
    return p


# ---------------------------------------------------------------- projects
def load_project(path, folder):
    """The scene of a .quasi project with real file paths; packed volumes are copied into `folder`."""
    archive = zipfile.ZipFile(path) if zipfile.is_zipfile(path) else None
    if archive:
        doc = json.loads(archive.read("project.json").decode("utf-8"))
    else:
        with open(path, encoding="utf-8") as f:
            doc = json.load(f)
    if doc.get("app") != "QuasiVol Studio":
        raise RuntimeError("This isn't a QuasiVol project.")
    scene, home = doc["scene"], os.path.dirname(os.path.abspath(path))

    def real(p):
        if not p.startswith("packed:"):
            return p if not p or os.path.isabs(p) else os.path.normpath(os.path.join(home, p))
        inside = p[len("packed:"):]
        names = [n for n in archive.namelist() if n == inside or (inside.endswith("/") and n.startswith(inside))]
        for name in names:
            to = os.path.normpath(os.path.join(folder, name))
            if not to.startswith(os.path.normpath(folder) + os.sep):
                raise RuntimeError("This project has a file name that points outside of it.")
            if os.path.isfile(to) and os.path.getsize(to) == archive.getinfo(name).file_size:
                continue
            if not os.path.isdir(os.path.dirname(to)):
                os.makedirs(os.path.dirname(to))
            with archive.open(name) as a, open(to, "wb") as b:
                shutil.copyfileobj(a, b)
        return os.path.normpath(os.path.join(folder, names[0] if len(names) == 1 else inside))

    for v in scene["volumes"]:
        v["path"] = real(v.get("path", ""))
    scene["environment"]["hdriPath"] = real(scene["environment"].get("hdriPath", ""))
    f = doc.get("fractal") or {}
    scene["lightning"] = {"settings": f.get("settings") or {}, "baked": baked_effects((f.get("baked") or {}).get("lightning")),
                          "merged": baked_effects((f.get("baked") or {}).get("merged"))}
    return scene


def sequence(path):
    """(file name for Arnold, first number or None): a single file, or name_####.vdb for a sequence."""
    if path.lower().endswith(".zip") or "::" in path:
        raise RuntimeError("Arnold can't read volumes inside %s. Unpack them first." % os.path.basename(path))
    if not os.path.isdir(path):
        return path, (0 if "#" in os.path.basename(path) else None)
    groups = {}
    for name in os.listdir(path):
        m = NUMBER.match(name)
        if m:
            groups.setdefault((m.group(1), len(m.group(2))), []).append((int(m.group(2)), name))
    if not groups:
        raise RuntimeError("There are no numbered .vdb files in %s" % path)
    (prefix, digits), files = max(groups.items(), key=lambda g: len(g[1]))
    if len(files) == 1:
        return os.path.join(path, files[0][1]), None
    return os.path.join(path, prefix + "#" * digits + ".vdb"), min(files)[0]


def simple_material(graph):
    """What Arnold's standard volume can show of a material: numbers, colors and one density grid."""
    nodes, notes = {n["id"]: n for n in graph["nodes"]}, []

    def source(node, key):
        l = next((l for l in graph["links"] if l["to"] == node["id"] and l["input"] == key), None)
        return nodes.get(l["from"]) if l else None

    out = next((n for n in graph["nodes"] if n["type"] == "output"), None)
    shader = source(out, "volume") if out else None
    m = {"grid": "density", "density": 1.0, "color": [0.8] * 3, "anisotropy": 0.0, "strength": 0.0, "emission": [1.0] * 3}
    if not shader or shader["type"] not in ("principled", "scatter"):
        return m, ["the material doesn't end in a Principled Volume, so a gray one is used"]
    values = shader["values"]
    for key in ("color", "anisotropy", "strength", "emission"):
        if source(shader, key):
            notes.append("the %s of the material comes from other nodes and has to be set by hand" % key)
        elif values.get(key):
            m[key] = values[key][:3] if len(values[key]) > 1 else values[key][0]
    m["density"] = (values.get("density") or [1])[0]
    node = source(shader, "density")
    if node is not None:
        m["density"] = 1.0
    while node is not None and node["type"] == "math" and node["options"].get("op") == "Multiply":
        a, b = source(node, "a"), source(node, "b")
        if a is not None and b is not None:
            break
        m["density"] *= node["values"]["b" if a is not None else "a"][0]
        node = a if a is not None else b
    if node is not None and node["type"] == "grid":
        m["grid"] = node["options"].get("grid", "density")
    elif node is not None:
        notes.append("the density of the material is more than a grid times a number; check it by hand")
    return m, notes


# ---------------------------------------------------------------- in Maya
def set_values(node, values):
    for name, v in values.items():
        attr = node + "." + name
        if not cmds.attributeQuery(name, node=node, exists=True):
            continue
        if isinstance(v, str):
            cmds.setAttr(attr, v, type="string")
        elif isinstance(v, (list, tuple)):
            cmds.setAttr(attr, *v, type="double3")
        else:
            cmds.setAttr(attr, v)


def move(node, data, mode, value_attr=None, value=lambda x: x):
    """Places a node and sets its keyframes. value_attr: one more attribute that moves, such as a light's power."""
    def one(t):
        return dict([("translate" + a, t["position"][i]) for i, a in enumerate("XYZ")] + [("rotate" + a, t["rotation"][i]) for i, a in enumerate("XYZ")] + [("scale" + a, t["scale"][i]) for i, a in enumerate("XYZ")])

    for name, v in one(data["transform"]).items():
        cmds.setAttr(node + "." + name, v)
    keys = data.get("keys") or []
    kind = {"linear": "linear", "constant": "step"}.get(mode, "auto")
    rows = [(k["frame"], one(k["transform"])) for k in keys]
    for name in (rows[0][1] if rows else {}):
        if len({r[name] for _, r in rows}) == 1:
            cmds.setAttr(node + "." + name, rows[0][1][name])
            continue
        for f, r in rows:
            cmds.setKeyframe(node, attribute=name, time=f, value=r[name], inTangentType="linear" if kind == "step" else kind, outTangentType=kind)
    if value_attr:
        key_number(value_attr, [(k["frame"], value(k["value"])) for k in keys], mode)


def key_number(where, keys, mode):
    """Keyframes for one attribute, or its value if it stays the same."""
    kind = {"linear": "linear", "constant": "step"}.get(mode, "auto")
    shape, attr = where.split(".")
    if len({v for _, v in keys}) == 1:
        cmds.setAttr(where, keys[0][1])
    for f, v in keys if len({v for _, v in keys}) > 1 else []:
        cmds.setKeyframe(shape, attribute=attr, time=f, value=v, inTangentType="linear" if kind == "step" else kind, outTangentType=kind)


def set_frame_rate(fps):
    """Gives the open scene this frame rate. Its keyframes stay on their frames."""
    names = [n for n, r in RATES.items() if abs(r - fps) < 1e-3] + ["%gfps" % round(fps, 3)]
    if cmds.currentUnit(query=True, time=True) in names:
        return
    for n in names:
        try:
            cmds.currentUnit(time=n, updateAnimation=False)
            return "the frame rate of this scene is now %g" % round(fps, 3)
        except RuntimeError:
            pass
    return "Maya has no frame rate of %g; the scene keeps its own" % round(fps, 3)


EFFECT_COLORS = {"lightning": "0.55 0.72 1", "drip": "1 1 1", "smoke": "0.8 0.8 0.82"}


def baked_effects(key):
    """The grids of the effects that are in the baked files, from what the project notes about its bake."""
    try:
        return [k for k, v in json.loads(key)[0] if v == "on" and re.fullmatch(r"(lightning|drip|smoke)\d*", k)]
    except (ValueError, TypeError, IndexError):
        return []


def switched_on(settings):
    """[(kind, grid, color)] of the effects that are switched on; the grids are called "drip", "drip2", ..."""
    found = []
    for kind, usual in EFFECT_COLORS.items():
        for n in range(1, 13):
            name = kind + (str(n) if n > 1 else "")
            if settings.get(name) in (True, "on"):
                color = [float(x) for x in str(settings.get(name + "_color") or usual).split()]
                found.append((kind, name, color if len(color) == 3 else [1.0, 1.0, 1.0]))
    return found


def missing_effects(names, notes):
    if names:
        notes.append("%s %s in the baked files; bake again to have %s here" % (" and ".join(names), "isn't" if len(names) == 1 else "aren't", "it" if len(names) == 1 else "them"))


def effects(scene, notes):
    """The in-house effects: the fractal's files once more for each, with a material for its grid."""
    l, fractal = scene.get("lightning") or {}, next((v for v in scene["volumes"] if v.get("id") == "fractal"), None)
    if not fractal:
        return []
    found, missing, there = [], [], l.get("baked")
    for kind, grid, color in switched_on(l.get("settings") or {}):
        if grid in (l.get("merged") or []):  # part of the fractal already
            continue
        if there and (not isinstance(there, list) or grid in there):
            found.append(dict(fractal, id=grid, name=(kind.capitalize() + " " + grid[len(kind):]).strip(), effect=(kind, grid, color)))
        else:
            missing.append(grid)
    missing_effects(missing, notes)
    return found


def effect_material(kind, grid, color, graph):
    if kind == "drip":  # the same stuff as the fractal
        material, more = simple_material(graph)
        return dict(material, grid=grid if material["grid"] == "density" else material["grid"]), []
    if kind == "smoke":
        return {"grid": grid, "density": 10.0, "color": color, "anisotropy": 0.0, "strength": 0.0, "emission": [1.0] * 3}, []
    return {"grid": grid, "density": 0.0, "color": [0.0] * 3, "anisotropy": 0.0, "strength": 1.0, "emission": color}, []


def import_scene(scene, name="QuasiVol"):
    """Adds the volumes, lights and camera of a scene to the open Maya scene."""
    if not cmds.pluginInfo("mtoa", query=True, loaded=True):
        cmds.loadPlugin("mtoa")
    notes, mode = [n for n in [set_frame_rate(scene["timeline"]["fps"])] if n], scene["timeline"]["interpolation"]
    top = cmds.group(empty=True, name=name)
    for v in scene["volumes"] + effects(scene, notes):
        if not v.get("path"):
            continue
        path, first = sequence(v["path"])
        node = cmds.createNode("transform", name=re.sub(r"\W", "_", v["name"]), parent=top)
        holder = node
        origin, undo = v.get("origin") or [0, 0, 0], v.get("undoBakedRotation") and any(v.get("bakedRotation") or [])
        if any(origin) or undo:
            # The volume inside the cube: turned back by the baked rotation, and moved by the pivot.
            holder = cmds.createNode("transform", name=node + "_volume", parent=node)
            inner = cmds.createNode("transform", name=node + "_pivot", parent=holder)
            if undo:
                # The opposite of X, then Y, then Z is Z, then Y, then X.
                cmds.setAttr(holder + ".rotateOrder", 5)
                cmds.setAttr(holder + ".rotate", *[-a for a in v["bakedRotation"]], type="double3")
            cmds.setAttr(inner + ".translate", *[-a for a in origin], type="double3")
            holder = inner
        shape = cmds.createNode("aiVolume", name=node + "Shape", parent=holder)
        effect = v.get("effect")
        glow = bool(effect) and effect[0] == "lightning"
        material, more = effect_material(*effect, graph=v["graph"]) if effect else simple_material(v["graph"])
        notes += ["%s: %s" % (v["name"], n) for n in more]
        set_values(shape, {"filename": path, "grids": material["grid"]})
        if first is not None:
            set_values(shape, {"useFrameExtension": True})
            offset = v.get("frameOffset", 0)
            cmds.expression(string="%s.frame = frame - %d;" % (shape, offset), object=shape, alwaysEvaluate=True)
        shader = cmds.shadingNode("aiStandardVolume", asShader=True, name=node + "_material")
        group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=shader + "SG")
        cmds.connectAttr(shader + ".outColor", group + ".volumeShader", force=True)
        set_values(shader, {"density": material["density"], "densityChannel": material["grid"], "scatter": 1.0, "scatterColor": material["color"], "scatterAnisotropy": material["anisotropy"],
                            "emissionMode": 1 if glow else 2 if material["strength"] else 0, "emissionChannel": material["grid"] if glow else "", "emission": material["strength"], "emissionColor": material["emission"]})
        cmds.sets(shape, edit=True, forceElement=group)
        move(node, v, mode)
        cmds.setAttr(node + ".visibility", bool(v.get("visible", True)))
    for l in scene["lights"]:
        kind = {"spot": "spotLight", "sun": "directionalLight"}.get(l["kind"], "pointLight")
        node = cmds.createNode("transform", name=re.sub(r"\W", "_", l["name"]), parent=top)
        shape = cmds.createNode(kind, name=node + "Shape", parent=node)
        strength = (lambda p: p) if l["kind"] == "sun" else (lambda p: p / (4 * math.pi))
        set_values(shape, {"color": l["color"], "intensity": strength(l["power"]), "decayRate": 2, "aiRadius": l.get("radius", 0), "aiAngle": l.get("sunAngle", 0.5)})
        if l["kind"] == "spot":
            soft = l["spotAngle"] * l["spotBlend"] / 2
            set_values(shape, {"coneAngle": l["spotAngle"], "penumbraAngle": -soft})
        move(node, l, mode, shape + ".intensity", strength)
        cmds.setAttr(node + ".visibility", bool(l.get("visible", True)))
    c = scene["camera"]
    node = cmds.createNode("transform", name="QuasiVol_camera", parent=top)
    shape = cmds.createNode("camera", name=node + "Shape", parent=node)
    inch = 1 / 25.4
    set_values(shape, {"focalLength": c["focalLength"], "horizontalFilmAperture": c["sensorWidth"] * inch, "verticalFilmAperture": c["sensorWidth"] * inch * scene["output"]["height"] / scene["output"]["width"],
                       "filmFit": 1, "nearClipPlane": 0.01, "aiEnableDOF": c["depthOfField"], "aiFocusDistance": c["focusDistance"], "aiApertureSize": c["focalLength"] / c["fStop"] / 2 / 1000})
    move(node, c, mode, shape + ".focalLength")
    if c.get("keys") and cmds.attributeQuery("aiFocusDistance", node=shape, exists=True):
        key_number(shape + ".aiFocusDistance", [(k["frame"], k.get("focus") or c["focusDistance"]) for k in c["keys"]], mode)
        key_number(shape + ".aiApertureSize", [(k["frame"], k["value"] / (k.get("fStop") or c["fStop"]) / 2 / 1000) for k in c["keys"]], mode)
    if cmds.upAxis(query=True, axis=True) == "y":
        cmds.setAttr(top + ".rotateX", -90)
    t = scene["timeline"]
    cmds.playbackOptions(minTime=t["start"], maxTime=max(t["end"], t["start"]))
    for a, b in (("width", "width"), ("height", "height")):
        cmds.setAttr("defaultResolution." + a, scene["output"][b])
    notes.append("the surroundings aren't transferred; add an Arnold sky dome light")
    for n in notes:
        cmds.warning("QuasiVol: " + n)
    cmds.select(top)
    return top


def selected_cube():
    for o in cmds.ls(selection=True, long=True, type="transform") or []:
        if cmds.listRelatives(o, shapes=True, fullPath=True, type="mesh"):
            return o
    raise RuntimeError("Select a cube first.")


def export_cube(path):
    """Writes the position, rotation, scale and motion of the selected cube as a .config file."""
    o, y_up = selected_cube(), cmds.upAxis(query=True, axis=True) == "y"
    p = cmds.xform(o + ".vtx[*]", query=True, objectSpace=True, translation=True)
    points = [p[i:i + 3] for i in range(0, len(p), 3)]
    lo, hi = [min(q[i] for q in points) for i in range(3)], [max(q[i] for q in points) for i in range(3)]
    center, size = [(a + b) / 2 for a, b in zip(lo, hi)], [(b - a) or 2 for a, b in zip(lo, hi)]

    def at(frame, near):
        m = cmds.getAttr(o + ".worldMatrix[0]", time=frame)
        return cube_placement([[m[j * 4 + i] for j in range(4)] for i in range(4)], center, size, y_up, near)

    first, last = int(cmds.playbackOptions(query=True, minTime=True)), int(cmds.playbackOptions(query=True, maxTime=True))
    unit = cmds.currentUnit(query=True, time=True)
    fps = RATES.get(unit) or float(re.sub(r"[^\d.]", "", unit) or 24)
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"app": "QuasiVol Studio", "version": 1, "placement": placement(o.split("|")[-1], first, max(first, last), fps, at)}, f, indent=2)


def ask_import(*_):
    path = (cmds.fileDialog2(fileFilter="QuasiVol project (*.quasi)", fileMode=1, caption="Import a QuasiVol project") or [None])[0]
    if path:
        name = os.path.splitext(os.path.basename(path))[0]
        import_scene(load_project(path, os.path.join(os.path.dirname(path), name + " volumes")), re.sub(r"\W", "_", name))


def ask_export(*_):
    selected_cube()
    path = (cmds.fileDialog2(fileFilter="Settings (*.config)", fileMode=0, caption="Save the cube") or [None])[0]
    if path:
        export_cube(path)


def add_cube(*_):
    c = cmds.polyCube(width=2, height=2, depth=2, name="quasivol_cube")[0]
    cmds.setAttr(cmds.listRelatives(c, shapes=True)[0] + ".overrideEnabled", 1)
    cmds.setAttr(cmds.listRelatives(c, shapes=True)[0] + ".overrideShading", 0)


def add_menu():
    """The QuasiVol menu in Maya's menu bar."""
    if cmds.menu("quasivolMenu", exists=True):
        cmds.deleteUI("quasivolMenu")
    cmds.menu("quasivolMenu", label="QuasiVol", parent="MayaWindow", tearOff=False)
    cmds.menuItem(label="Import project...", command=ask_import)
    cmds.menuItem(label="Add a placement cube", command=add_cube)
    cmds.menuItem(label="Save the cube...", command=ask_export)


if cmds and not cmds.about(batch=True):
    add_menu()
