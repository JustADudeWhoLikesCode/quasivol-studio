"""Builds a QuasiVol scene in Blender: volumes with their materials, lights, camera, world and render settings.

`scene` is the "scene" part of a .quasi project, described in docs/FILE_FORMAT.md. Both programs
use Z as the up axis, the same rotation order and nearly the same material nodes.
"""

import copy
import json
import math
import os
import re

import bpy
from mathutils import Euler, Matrix, Vector

NUMBER = re.compile(r"^(.*?)(\d+)\.vdb$", re.IGNORECASE)


# ---------------------------------------------------------------- animation
def fcurves(id_block):
    action = id_block.animation_data.action
    if hasattr(action, "fcurves"):
        return action.fcurves
    from bpy_extras.anim_utils import action_get_channelbag_for_slot  # Blender 5
    return action_get_channelbag_for_slot(action, id_block.animation_data.action_slot).fcurves


def tangent(u, v, su, sv):
    return 0.0 if u * v <= 0 else (su + sv) * 3 / ((2 * sv + su) / u + (sv + 2 * su) / v)


def animate(id_block, path, frames, values, mode):
    """Keyframes for a property with one or three parts, moving exactly like in QuasiVol Studio."""
    rows = [v if isinstance(v, (list, tuple)) else [v] for v in values]
    for f, row in zip(frames, rows):
        setattr(id_block, path, row if len(row) > 1 else row[0])
        id_block.keyframe_insert(path, frame=f)
    for c in fcurves(id_block):
        if c.data_path != path:
            continue
        y = [r[c.array_index] for r in rows]
        slope = [0.0] * len(y)
        for i in range(1, len(y) - 1):
            a, b = frames[i] - frames[i - 1], frames[i + 1] - frames[i]
            slope[i] = tangent((y[i] - y[i - 1]) / a, (y[i + 1] - y[i]) / b, a, b)
        for i, k in enumerate(c.keyframe_points):
            k.interpolation = {"linear": "LINEAR", "constant": "CONSTANT"}.get(mode, "BEZIER")
            k.handle_left_type = k.handle_right_type = "FREE"
            before = (frames[i] - frames[i - 1]) / 3 if i else 1
            after = (frames[i + 1] - frames[i]) / 3 if i + 1 < len(y) else 1
            k.handle_left = (frames[i] - before, y[i] - slope[i] * before)
            k.handle_right = (frames[i] + after, y[i] + slope[i] * after)


def place(obj, data, mode):
    """Position, rotation and scale of an object, with their keyframes."""
    obj.rotation_mode = "XYZ"
    t = data["transform"]
    obj.location, obj.scale = t["position"], t["scale"]
    obj.rotation_euler = [math.radians(a) for a in t["rotation"]]
    keys = data.get("keys") or []
    if len(keys) == 1:
        place(obj, {"transform": keys[0]["transform"]}, mode)
    elif keys:
        frames = [k["frame"] for k in keys]
        for path, name in (("location", "position"), ("rotation_euler", "rotation"), ("scale", "scale")):
            rows = [[math.radians(a) for a in k["transform"][name]] if name == "rotation" else k["transform"][name] for k in keys]
            if any(r != rows[0] for r in rows):
                animate(obj, path, frames, rows, mode)
            else:
                setattr(obj, path, rows[0])


def animate_value(id_block, path, data, mode, name="value", usual=0):
    """Keyframes for one number of an object. usual: what counts where a keyframe doesn't have it."""
    keys = data.get("keys") or []
    values = [k.get(name) or usual for k in keys]
    if len(set(values)) > 1:
        animate(id_block, path, [k["frame"] for k in keys], values, mode)
    elif keys:
        owner, _, last = path.rpartition(".")
        setattr(getattr(id_block, owner) if owner else id_block, last, values[0])


# ---------------------------------------------------------------- materials
MATH = {"Square Root": "SQRT", "Inverse Square Root": "INVERSE_SQRT", "Smooth Minimum": "SMOOTH_MIN", "Smooth Maximum": "SMOOTH_MAX", "Truncate": "TRUNC",
        "Fraction": "FRACT", "Ping-Pong": "PINGPONG", "Hyperbolic Tangent": "TANH", "To Radians": "RADIANS", "To Degrees": "DEGREES"}


def const(name):
    return name.upper().replace(" ", "_").replace("-", "_")


# type: (Blender node, {our input: Blender input}, {our output: Blender output})
NODES = {
    "output": ("ShaderNodeOutputMaterial", {"volume": "Volume"}, {}),
    "grid": ("ShaderNodeAttribute", {}, {"value": "Fac", "color": "Color"}),
    "coords": ("ShaderNodeTexCoord", {}, {"generated": "Generated", "object": "Object", "world": "Object"}),
    "value": ("ShaderNodeValue", {}, {"value": "Value"}),
    "rgb": ("ShaderNodeRGB", {}, {"color": "Color"}),
    "time": ("ShaderNodeCombineXYZ", {}, {}),
    "principled": ("ShaderNodeVolumePrincipled", {"color": "Color", "density": "Density", "anisotropy": "Anisotropy", "absorption": "Absorption Color", "strength": "Emission Strength",
                   "emission": "Emission Color", "blackbody": "Blackbody Intensity", "tint": "Blackbody Tint", "temperature": "Temperature"}, {"shader": "Volume"}),
    "scatter": ("ShaderNodeVolumeScatter", {"color": "Color", "density": "Density", "anisotropy": "Anisotropy"}, {"shader": "Volume"}),
    "absorb": ("ShaderNodeVolumeAbsorption", {"color": "Color", "density": "Density"}, {"shader": "Volume"}),
    "emission": ("ShaderNodeEmission", {"color": "Color", "strength": "Strength"}, {"shader": "Emission"}),
    "mixshader": ("ShaderNodeMixShader", {"fac": 0, "a": 1, "b": 2}, {"shader": "Shader"}),
    "addshader": ("ShaderNodeAddShader", {"a": 0, "b": 1}, {"shader": "Shader"}),
    "math": ("ShaderNodeMath", {"a": 0, "b": 1, "c": 2}, {"value": "Value"}),
    "ramp": ("ShaderNodeValToRGB", {"fac": 0}, {"color": "Color", "alpha": "Alpha"}),
    "maprange": ("ShaderNodeMapRange", {"value": "Value", "a": "From Min", "b": "From Max", "c": "To Min", "d": "To Max", "steps": "Steps"}, {"value": "Result"}),
    "clamp": ("ShaderNodeClamp", {"value": "Value", "min": "Min", "max": "Max"}, {"value": "Result"}),
    "blackbody": ("ShaderNodeBlackbody", {"t": "Temperature"}, {"color": "Color"}),
    "sepxyz": ("ShaderNodeSeparateXYZ", {"vector": 0}, {"x": "X", "y": "Y", "z": "Z"}),
    "comxyz": ("ShaderNodeCombineXYZ", {"x": 0, "y": 1, "z": 2}, {"vector": 0, "color": 0}),
    "mix": ("ShaderNodeMix", {"fac": "Factor_Float", "a": "A_Color", "b": "B_Color"}, {"color": "Result_Color"}),
    "hsv": ("ShaderNodeHueSaturation", {"color": "Color", "h": "Hue", "s": "Saturation", "v": "Value", "fac": "Fac"}, {"color": "Color"}),
    "brightcontrast": ("ShaderNodeBrightContrast", {"color": 0, "b": 1, "k": 2}, {"color": "Color"}),
    "gamma": ("ShaderNodeGamma", {"color": 0, "g": 1}, {"color": "Color"}),
    "invert": ("ShaderNodeInvert", {"fac": 0, "color": 1}, {"color": "Color"}),
    "bw": ("ShaderNodeRGBToBW", {"color": 0}, {"value": 0}),
    "noise": ("ShaderNodeTexNoise", {"vector": "Vector", "scale": "Scale", "detail": "Detail", "rough": "Roughness", "lac": "Lacunarity", "dist": "Distortion"}, {"value": 0, "color": "Color"}),
    "voronoi": ("ShaderNodeTexVoronoi", {"vector": "Vector", "scale": "Scale", "rnd": "Randomness"}, {"value": "Distance", "color": "Color"}),
    "wave": ("ShaderNodeTexWave", {"vector": "Vector", "scale": "Scale", "dist": "Distortion", "detail": "Detail", "phase": "Phase Offset"}, {"value": "Fac"}),
    "gradient": ("ShaderNodeTexGradient", {"vector": "Vector"}, {"value": "Fac"}),
    "whitenoise": ("ShaderNodeTexWhiteNoise", {"vector": "Vector"}, {"value": "Value"}),
    "mapping": ("ShaderNodeMapping", {"vector": "Vector", "loc": "Location", "rot": "Rotation", "scale": "Scale"}, {"vector": "Vector"}),
    "vectormath": ("ShaderNodeVectorMath", {"a": 0, "b": 1, "s": "Scale"}, {"vector": "Vector", "value": "Value"}),
}


def socket(sockets, key):
    if isinstance(key, int):
        return sockets[key]
    return next((s for s in sockets if s.identifier == key), None) or next(s for s in sockets if s.name == key)


def set_options(node, kind, o, notes):
    """The settings of a node that aren't sockets."""
    if kind == "grid":
        node.attribute_name = o.get("grid", "density")
    elif kind == "principled":
        # The graph says where density and temperature come from.
        for name in ("Density Attribute", "Color Attribute", "Temperature Attribute"):
            if name in node.inputs:
                node.inputs[name].default_value = ""
    elif kind == "math":
        node.operation = MATH.get(o.get("op"), const(o.get("op", "Add")))
        node.use_clamp = o.get("clamp") == "On"
    elif kind == "maprange":
        node.interpolation_type = {"Smooth": "SMOOTHSTEP", "Smoother": "SMOOTHERSTEP"}.get(o.get("mode"), const(o.get("mode", "Linear")))
        node.clamp = o.get("clamp", "On") == "On"
    elif kind == "mix":
        node.data_type, node.blend_type = "RGBA", const(o.get("mode", "Mix"))
        node.clamp_factor = True
    elif kind == "voronoi":
        node.feature = {"Second nearest": "F2", "Edge distance": "DISTANCE_TO_EDGE"}.get(o.get("mode"), "F1")
    elif kind == "wave":
        node.wave_type = const(o.get("mode", "Bands"))
    elif kind == "gradient":
        node.gradient_type = const(o.get("mode", "Linear"))
    elif kind == "vectormath":
        node.operation = const(o.get("op", "Add"))


def driven(tree, expression, at):
    node = tree.nodes.new("ShaderNodeValue")
    node.location, node.label = at, "Time"
    node.outputs[0].driver_add("default_value").driver.expression = expression
    return node


def material(name, graph, fps, notes):
    """Rebuilds a material of the app from Blender's nodes."""
    mat = bpy.data.materials.new(name)
    if mat.node_tree is None:
        mat.use_nodes = True
    tree = mat.node_tree
    tree.nodes.clear()
    made, outputs = {}, {}
    linked = {(l["to"], l["input"]) for l in graph["links"]}
    for n in graph["nodes"]:
        kind, at = n["type"], (n["x"] * 1.1, -n["y"] * 1.1)
        if kind == "time":
            outputs[n["id"], "frame"] = driven(tree, "frame", at).outputs[0]
            outputs[n["id"], "seconds"] = driven(tree, f"frame/{fps:g}", (at[0], at[1] - 120)).outputs[0]
            continue
        if kind not in NODES:
            notes.append(f"the node {kind} has no counterpart in Blender and was left out")
            continue
        blender, ins, outs = NODES[kind]
        node = tree.nodes.new(blender)
        node.location, node.label, node.mute = at, n.get("label", ""), bool(n.get("muted"))
        set_options(node, kind, n.get("options", {}), notes)
        values = n.get("values", {})
        if kind == "value":
            node.outputs[0].default_value = (values.get("v") or [0])[0]
        if kind == "rgb":
            node.outputs[0].default_value = [*(values.get("c") or [1, 1, 1])[:3], 1]
        if kind == "ramp" and n.get("ramp"):
            r, ramp = n["ramp"], node.color_ramp
            ramp.interpolation = {"Ease": "EASE", "Smooth": "CARDINAL", "Constant": "CONSTANT"}.get(r.get("mode"), "LINEAR")
            stops = sorted(r["stops"], key=lambda s: s["position"])
            if len(stops) > 32:
                notes.append("Blender's color ramps have at most 32 colors; the others were left out")
            while len(ramp.elements) > 1:
                ramp.elements.remove(ramp.elements[-1])
            for i, s in enumerate(stops[:32]):
                e = ramp.elements[0] if i == 0 else ramp.elements.new(s["position"])
                e.position, e.color = s["position"], [*s["color"], 1][:4]
        for key, target in ins.items():
            v = values.get(key)
            if v and (n["id"], key) not in linked and kind != "output":
                s = socket(node.inputs, target)
                if kind == "mapping" and key == "rot":
                    v = [math.radians(a) for a in v]
                if hasattr(s, "default_value"):
                    s.default_value = v[0] if len(v) == 1 else [*v[:3], 1] if s.type == "RGBA" else v[:3]
        made[n["id"]] = (node, ins)
        for key, source in outs.items():
            outputs[n["id"], key] = socket(node.outputs, source)
        if kind == "coords":
            world = tree.nodes.new("ShaderNodeNewGeometry")
            world.location = (at[0], at[1] - 260)
            outputs[n["id"], "world"] = world.outputs["Position"]
    for l in graph["links"]:
        source, target = outputs.get((l["from"], l["output"])), made.get(l["to"])
        if source and target and l["input"] in target[1]:
            tree.links.new(source, socket(target[0].inputs, target[1][l["input"]]))
    # Glow that follows the density: Blender's node keeps the two apart.
    for n in graph["nodes"]:
        if n["type"] == "principled" and n.get("options", {}).get("glow", "Follows density") == "Follows density":
            node = made[n["id"]][0]
            density = node.inputs["Density"]
            for name in ("Emission Strength", "Blackbody Intensity"):
                s = node.inputs[name]
                if not s.is_linked and s.default_value == 0:
                    continue
                m = tree.nodes.new("ShaderNodeMath")
                m.operation, m.label = "MULTIPLY", "Follows density"
                m.location = (node.location.x - 180, node.location.y - 200)
                for i, side in enumerate((s, density)):
                    if side.is_linked:
                        tree.links.new(side.links[0].from_socket, m.inputs[i])
                    else:
                        m.inputs[i].default_value = side.default_value
                tree.links.new(m.outputs[0], s)
    return mat


# ---------------------------------------------------------------- volumes
def sequence(path):
    """(first file, first number, last number) of a volume path; the numbers are None for a single file."""
    if path.lower().endswith(".zip") or "::" in path:
        raise RuntimeError(f"Blender can't read volumes inside {os.path.basename(path)}. Unpack them first.")
    if os.path.isdir(path):
        folder, prefix, digits = path, None, None
    elif "#" in os.path.basename(path):
        folder, name = os.path.split(path)
        prefix, digits = name[:name.index("#")], name.count("#")
    else:
        return path, None, None
    groups = {}
    for name in os.listdir(folder):
        m = NUMBER.match(name)
        if m and (prefix is None or m.group(1) == prefix) and (digits is None or len(m.group(2)) >= digits):
            groups.setdefault(m.group(1), []).append((int(m.group(2)), name))
    if not groups:
        single = [n for n in os.listdir(folder) if n.lower().endswith(".vdb")]
        if len(single) == 1:
            return os.path.join(folder, single[0]), None, None
        raise RuntimeError(f"there are no numbered .vdb files in {folder}")
    files = sorted(max(groups.values(), key=len))
    if len(files) == 1:
        return os.path.join(folder, files[0][1]), None, None
    return os.path.join(folder, files[0][1]), files[0][0], files[-1][0]


def add_volume(collection, v, mode, fps, beside, notes):
    """Adds a volume or a sequence, with its material and placement."""
    path, first, last = sequence(v["path"])
    if not os.path.isfile(path):
        notes.append(f"the file of {v['name']} can't be found: {path}")
    # Not Blender's import command, which would read the whole first file.
    data = bpy.data.volumes.new(v["name"])
    data.filepath = path
    if beside:
        try:
            data.filepath = "//" + os.path.relpath(path, beside)
        except ValueError:
            pass  # on another drive
    if first is not None:
        data.is_sequence = True
        data.frame_start = first + v.get("frameOffset", 0)
        data.frame_offset = first - 1
        data.frame_duration = last - first + 1
        data.sequence_mode = {"loop": "REPEAT", "hide": "CLIP"}.get(v.get("sequenceEnd"), "EXTEND")
    obj = bpy.data.objects.new(v["name"], data)
    collection.objects.link(obj)
    data.materials.append(material(v["name"], v["graph"], fps, notes))
    data.render.space = "WORLD"  # density and glow are per unit of the scene, however large the volume is
    if hasattr(obj, "cycles") and hasattr(data, "cycles"):
        data.cycles.volume_interpolation = "CUBIC" if v.get("interpolation") == "cubic" else "LINEAR"
    origin = Vector(v.get("origin") or (0, 0, 0))
    undo = Euler([math.radians(a) for a in v.get("bakedRotation") or (0, 0, 0)]).to_matrix().inverted() if v.get("undoBakedRotation") else Matrix.Identity(3)
    if origin.length or undo != Matrix.Identity(3):
        # The cube: an empty with its position, rotation and scale, holding the volume.
        holder = bpy.data.objects.new(v["name"] + " placement", None)
        holder.empty_display_type = "CUBE"
        collection.objects.link(holder)
        obj.parent = holder
        obj.rotation_euler = undo.to_euler("XYZ")
        obj.location = undo @ -origin
        place(holder, v, mode)
    else:
        place(obj, v, mode)
    obj.hide_render = obj.hide_viewport = not v.get("visible", True)
    return obj


# ---------------------------------------------------------------- lights, camera, world, output
def add_light(collection, l, mode):
    data = bpy.data.lights.new(l["name"], {"spot": "SPOT", "sun": "SUN"}.get(l["kind"], "POINT"))
    data.color, data.energy = l["color"], l["power"]
    if l["kind"] == "sun":
        data.angle = math.radians(l.get("sunAngle", 0.5))
    else:
        data.shadow_soft_size = l.get("radius", 0.1)
    if l["kind"] == "spot":
        data.spot_size, data.spot_blend = math.radians(l["spotAngle"]), l["spotBlend"]
    obj = bpy.data.objects.new(l["name"], data)
    collection.objects.link(obj)
    place(obj, l, mode)
    animate_value(data, "energy", l, mode)
    obj.hide_render = obj.hide_viewport = not l.get("visible", True)


def add_camera(scene, collection, c, mode):
    """Adds the camera and makes it the active one."""
    data = bpy.data.cameras.new("Camera")
    data.lens, data.sensor_width = max(c["focalLength"], 1), c["sensorWidth"]
    data.dof.use_dof, data.dof.focus_distance, data.dof.aperture_fstop = c["depthOfField"], c["focusDistance"], c["fStop"]
    data.clip_start, data.clip_end = 0.01, 10000
    obj = bpy.data.objects.new("Camera", data)
    collection.objects.link(obj)
    place(obj, c, mode)
    animate_value(data, "lens", c, mode)
    animate_value(data, "dof.focus_distance", c, mode, "focus", c["focusDistance"])
    animate_value(data, "dof.aperture_fstop", c, mode, "fStop", c["fStop"])
    scene.camera = obj


def add_world(scene, e, notes):
    """The surroundings: a color, a gradient, a picture or a sky, and fog."""
    world = bpy.data.worlds.new("Surroundings")
    if world.node_tree is None:
        world.use_nodes = True
    tree = world.node_tree
    tree.nodes.clear()

    def new(kind, x, y, **settings):
        n = tree.nodes.new(kind)
        n.location = (x, y)
        for k, v in settings.items():
            setattr(n, k, v)
        return n

    out, back = new("ShaderNodeOutputWorld", 600, 0), new("ShaderNodeBackground", 380, 0)
    tree.links.new(back.outputs[0], out.inputs["Surface"])
    back.inputs["Strength"].default_value = e["strength"]
    color = None
    if e["mode"] == "solid":
        back.inputs["Color"].default_value = [*(a * b for a, b in zip(e["color"], e["tint"])), 1]
    elif e["mode"] == "gradient":
        # The same formula: height to a power, from the horizon to the top and the bottom.
        coord, split = new("ShaderNodeTexCoord", -900, 0), new("ShaderNodeSeparateXYZ", -720, 0)
        tree.links.new(coord.outputs["Generated"], split.inputs[0])
        height, power, side = new("ShaderNodeMath", -540, 100, operation="ABSOLUTE"), new("ShaderNodeMath", -360, 100, operation="POWER"), new("ShaderNodeMath", -540, -100, operation="GREATER_THAN")
        power.inputs[1].default_value, side.inputs[1].default_value = 1 / max(0.1, 1 + e["horizonSharpness"]), 0
        tree.links.new(split.outputs["Z"], height.inputs[0]); tree.links.new(split.outputs["Z"], side.inputs[0]); tree.links.new(height.outputs[0], power.inputs[0])
        ends, mix = new("ShaderNodeMix", -180, -100, data_type="RGBA"), new("ShaderNodeMix", 20, 0, data_type="RGBA")
        for node, key, name in ((ends, "A_Color", "bottom"), (ends, "B_Color", "top"), (mix, "A_Color", "horizon")):
            socket(node.inputs, key).default_value = [*e[name], 1]
        tree.links.new(side.outputs[0], socket(ends.inputs, "Factor_Float")); tree.links.new(power.outputs[0], socket(mix.inputs, "Factor_Float"))
        tree.links.new(socket(ends.outputs, "Result_Color"), socket(mix.inputs, "B_Color"))
        color = socket(mix.outputs, "Result_Color")
    elif e["mode"] == "sky":
        sky = new("ShaderNodeTexSky", -200, 0)
        kinds = [i.identifier for i in sky.bl_rna.properties["sky_type"].enum_items]
        sky.sky_type = next(k for k in ("MULTIPLE_SCATTERING", "NISHITA", kinds[0]) if k in kinds)
        sky.sun_elevation, sky.sun_rotation = math.radians(e["sunElevation"]), math.radians(90 - e["sunRotation"] - e["rotation"])
        sky.sun_intensity = e["sunIntensity"]
        back.inputs["Strength"].default_value = e["strength"] * 0.1
        color = sky.outputs[0]
        notes.append("Blender's own sky is used, which differs a little in color and brightness")
    elif e.get("hdriPath"):
        coord, turn, image = new("ShaderNodeTexCoord", -760, 0), new("ShaderNodeMapping", -560, 0), new("ShaderNodeTexEnvironment", -340, 0)
        turn.inputs["Rotation"].default_value = (0, 0, -math.radians(e["rotation"]))
        tree.links.new(coord.outputs["Generated"], turn.inputs[0]); tree.links.new(turn.outputs[0], image.inputs[0])
        try:
            image.image = bpy.data.images.load(e["hdriPath"], check_existing=True)
        except RuntimeError:
            notes.append(f"the picture {e['hdriPath']} can't be opened")
        color = image.outputs[0]
    if color:
        if e["tint"] != [1, 1, 1]:
            tint = new("ShaderNodeMix", 200, -120, data_type="RGBA", blend_type="MULTIPLY")
            socket(tint.inputs, "Factor_Float").default_value = 1
            socket(tint.inputs, "B_Color").default_value = [*e["tint"], 1]
            tree.links.new(color, socket(tint.inputs, "A_Color"))
            color = socket(tint.outputs, "Result_Color")
        tree.links.new(color, back.inputs["Color"])
    if not e.get("visibleToCamera", True):
        path, hide = new("ShaderNodeLightPath", 0, 260), new("ShaderNodeMath", 200, 200, operation="MULTIPLY_ADD")
        hide.inputs[1].default_value, hide.inputs[2].default_value = -back.inputs["Strength"].default_value, back.inputs["Strength"].default_value
        tree.links.new(path.outputs["Is Camera Ray"], hide.inputs[0]); tree.links.new(hide.outputs[0], back.inputs["Strength"])
    scene.world = world


def frame_rate(fps):
    """Blender keeps 23.976 as 24 / 1.001."""
    whole = max(1, round(fps))
    if abs(fps - whole) < 1e-3:
        return whole, 1.0
    if abs(whole / 1.001 - fps) < 6e-3:
        return whole, 1.001
    whole = max(1, math.ceil(fps))
    return whole, whole / fps


def set_output(scene, s, frame):
    """Size, frame range, frame rate and quality of the render."""
    r, o, t, q = scene.render, s["output"], s["timeline"], s["render"]
    r.resolution_x, r.resolution_y, r.resolution_percentage = o["width"], o["height"], o["percent"]
    r.fps, r.fps_base = frame_rate(t["fps"])
    r.film_transparent = o["transparent"]
    r.use_simplify, r.simplify_volumes = True, 0.25  # only the live view gets coarser
    scene.frame_start, scene.frame_end, scene.frame_step = max(0, t["start"]), max(0, t["end"], t["start"]), max(1, t["step"])
    scene.frame_current = int(frame if frame is not None else t["start"])
    try:
        r.engine = "CYCLES"
        c = scene.cycles
        c.samples, c.adaptive_threshold, c.use_adaptive_sampling = q["samples"], q["noiseThreshold"], q["adaptive"]
        c.volume_bounces, c.max_bounces = q["maxBounces"], max(12, q["maxBounces"])
        c.sample_clamp_direct, c.sample_clamp_indirect = q["clampDirect"], q["clampIndirect"]
    except (TypeError, AttributeError):
        pass  # Cycles is turned off
    view = scene.view_settings
    try:
        view.view_transform = {"agx": "AgX", "filmic": "Filmic", "raw": "Raw"}.get(o["view"], "Standard")
    except TypeError:
        pass
    view.exposure, view.gamma = o["exposure"], o["gamma"]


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


def effects(data, notes):
    """The in-house effects: the fractal's files once more for each, with a material for its grid."""
    l, fractal = data.get("lightning") or {}, next((v for v in data["volumes"] if v.get("id") == "fractal"), None)
    if not fractal:
        return []
    node = lambda i, kind, x, values={}, options={}: {"id": i, "type": kind, "x": x, "y": 0, "values": values, "options": options}
    link = lambda a, output, b, key: {"from": a, "output": output, "to": b, "input": key}
    found, missing, there = [], [], l.get("baked")
    for kind, grid, color in switched_on(l.get("settings") or {}):
        if grid in (l.get("merged") or []):  # part of the fractal already
            continue
        if not there or (isinstance(there, list) and grid not in there):
            missing.append(grid)
            continue
        if kind == "lightning":  # shines where the grid says so
            graph = {"links": [link(3, "value", 2, "strength"), link(2, "shader", 1, "volume")], "nodes": [
                node(1, "output", 500), node(2, "emission", 260, {"color": color, "strength": [1]}), node(3, "grid", 0, {}, {"grid": grid})]}
        elif kind == "smoke":
            graph = {"links": [link(3, "value", 4, "a"), link(4, "value", 2, "density"), link(2, "shader", 1, "volume")], "nodes": [
                node(1, "output", 700), node(2, "principled", 460, {"color": color, "density": [1], "strength": [0]}), node(3, "grid", 0, {}, {"grid": grid}),
                node(4, "math", 220, {"a": [1], "b": [10]}, {"op": "Multiply"})]}
        else:  # the same stuff as the fractal
            graph = copy.deepcopy(fractal["graph"])
            for n in graph["nodes"]:
                if n["type"] == "grid" and n.get("options", {}).get("grid", "density") == "density":
                    n.setdefault("options", {})["grid"] = grid
        found.append(dict(fractal, id=grid, name=(kind.capitalize() + " " + grid[len(kind):]).strip(), graph=graph))
    missing_effects(missing, notes)
    return found


def build(scene, data, frame=None, beside=None, everything=True, collection=None):
    """Adds the scene; returns notes. With everything=False: only the volumes."""
    notes = []
    mode, fps = data["timeline"]["interpolation"], max(1, data["timeline"]["fps"])
    if collection is None:
        collection = scene.collection
    for v in data["volumes"] + effects(data, notes):
        if v.get("path"):
            add_volume(collection, v, mode, fps, beside, notes)
    if everything:
        for l in data["lights"]:
            add_light(collection, l, mode)
        add_camera(scene, collection, data["camera"], mode)
        add_world(scene, data["environment"], notes)
        set_output(scene, data, frame)
    return notes
