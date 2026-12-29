# SPDX-License-Identifier: MIT
"""QuasiVol Studio for Blender: opens .quasi projects, and writes a cube as a .config file."""

import json
import os
import shutil
import zipfile

import bpy
from bpy.props import BoolProperty, StringProperty
from bpy_extras.io_utils import ExportHelper, ImportHelper

from . import build, cube

bl_info = {
    "name": "QuasiVol Studio",
    "author": "QuasiVol Studio contributors",
    "version": (0, 1, 0),
    "blender": (4, 2, 0),
    "location": "File > Import, and the QuasiVol tab in the 3D view's sidebar (N)",
    "description": "Open QuasiVol projects, and place fractals with a cube",
    "category": "Import-Export",
}


def load_project(path, folder):
    """The scene of a project with real file paths; packed volumes are copied into `folder`."""
    if not zipfile.is_zipfile(path):
        with open(path, encoding="utf-8") as f:
            doc = json.load(f)
        archive = None
    else:
        archive = zipfile.ZipFile(path)
        doc = json.loads(archive.read("project.json"))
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
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with archive.open(name) as a, open(to, "wb") as b:
                shutil.copyfileobj(a, b)
        return os.path.normpath(os.path.join(folder, names[0] if len(names) == 1 else inside))

    for v in scene["volumes"]:
        v["path"] = real(v.get("path", ""))
    e = scene["environment"]
    e["hdriPath"] = real(e.get("hdriPath", ""))
    f = doc.get("fractal") or {}
    scene["lightning"] = {"settings": f.get("settings") or {}, "baked": build.baked_effects((f.get("baked") or {}).get("lightning")),
                          "merged": build.baked_effects((f.get("baked") or {}).get("merged"))}
    return scene


class QUASIVOL_OT_import(bpy.types.Operator, ImportHelper):
    """Add the volumes of a QuasiVol Studio project, with their materials and motion"""
    bl_idname = "quasivol.import_project"
    bl_label = "Import QuasiVol project"
    bl_options = {"REGISTER", "UNDO"}
    filename_ext = ".quasi"
    filter_glob: StringProperty(default="*.quasi", options={"HIDDEN"})
    everything: BoolProperty(name="Lights, camera and render settings", default=True, description="Otherwise only the volumes are added")

    def execute(self, context):
        name = os.path.splitext(os.path.basename(self.filepath))[0]
        try:
            data = load_project(self.filepath, os.path.join(os.path.dirname(self.filepath), name + " volumes"))
            if not any(v.get("path") for v in data["volumes"]):
                self.report({"WARNING"}, "This project has no baked volume yet. Bake it in QuasiVol Studio and save it again.")
            group = bpy.data.collections.new(name)
            context.scene.collection.children.link(group)
            notes = build.build(context.scene, data, everything=self.everything, collection=group)
        except (RuntimeError, OSError, ValueError, KeyError, zipfile.BadZipFile) as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        for n in notes:
            self.report({"WARNING"}, n)
        return {"FINISHED"}


class QUASIVOL_OT_add_cube(bpy.types.Operator):
    """Add a cube that stands for the fractal: turn, move, scale and animate it"""
    bl_idname = "quasivol.add_cube"
    bl_label = "Add a placement cube"
    bl_options = {"REGISTER", "UNDO"}

    def execute(self, context):
        bpy.ops.mesh.primitive_cube_add(size=2, location=(0, 0, 0))
        o = context.object
        o.name, o.display_type, o.hide_render = "QuasiVol cube", "WIRE", True
        return {"FINISHED"}


class QUASIVOL_OT_export_cube(bpy.types.Operator, ExportHelper):
    """Write the position, rotation, scale and motion of the active object for QuasiVol Studio"""
    bl_idname = "quasivol.export_cube"
    bl_label = "Save the cube for QuasiVol"
    filename_ext = ".config"
    filter_glob: StringProperty(default="*.config", options={"HIDDEN"})

    @classmethod
    def poll(cls, context):
        return context.object is not None and context.object.type == "MESH"

    def execute(self, context):
        try:
            p, notes = cube.placement(context.scene, context.object)
            with open(self.filepath, "w", encoding="utf-8") as f:
                json.dump({"app": "QuasiVol Studio", "version": 1, "placement": p}, f, indent=2, ensure_ascii=False)
        except (RuntimeError, OSError) as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        for n in notes:
            self.report({"WARNING"}, n)
        self.report({"INFO"}, "Saved. In QuasiVol Studio: File > Read a cube.")
        return {"FINISHED"}


class QUASIVOL_PT_panel(bpy.types.Panel):
    """The add-on's tab in the sidebar of the 3D view."""
    bl_label = "QuasiVol Studio"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "QuasiVol"

    def draw(self, _context):
        c = self.layout.column()
        c.operator(QUASIVOL_OT_import.bl_idname, icon="IMPORT")
        c.separator()
        c.operator(QUASIVOL_OT_add_cube.bl_idname, icon="CUBE")
        c.operator(QUASIVOL_OT_export_cube.bl_idname, icon="EXPORT")


def menu(self, _context):
    self.layout.operator(QUASIVOL_OT_import.bl_idname, text="QuasiVol Studio (.quasi)")


CLASSES = (QUASIVOL_OT_import, QUASIVOL_OT_add_cube, QUASIVOL_OT_export_cube, QUASIVOL_PT_panel)


def register():
    for c in CLASSES:
        bpy.utils.register_class(c)
    bpy.types.TOPBAR_MT_file_import.append(menu)


def unregister():
    bpy.types.TOPBAR_MT_file_import.remove(menu)
    for c in reversed(CLASSES):
        bpy.utils.unregister_class(c)
