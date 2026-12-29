# The .quasi file

A project file, in the way a `.blend` file is one. It is a **ZIP archive**, so any ZIP program opens it.

| Entry | |
| --- | --- |
| `mimetype` | the first entry, not compressed: `application/vnd.quasivol.project` |
| `project.json` | everything that is set, as UTF-8 JSON |
| `thumbnail.png` | optional small picture |
| `volumes/…` | optional: the packed volumes, OpenVDB files |
| `images/…` | optional: the packed HDRI picture |
| `meshes/…` | optional: the mesh of Fractalize, as one `.qvmesh` file |

A bare `project.json` with the extension `.quasi` is valid too. The examples are such files, so that Git shows their changes.

## project.json

```json
{
  "app": "QuasiVol Studio",
  "format": 1,
  "fractal": {
    "settings": { "power": "8", "resolution": "512", "julia_mix": "keys(1 0 smooth, 60 1)" },
    "curves": {},
    "animated": false,
    "output": "bulb.vdb",
    "baked": { "path": "bulb.vdb", "key": "…", "animated": false, "first": 1, "last": 1 }
  },
  "scene": { "volumes": [], "lights": [], "camera": {}, "environment": {}, "render": {}, "bloom": {}, "output": {}, "timeline": {} },
  "pack": { "volumes": false, "sequences": false, "mesh": false, "meshFrames": false, "images": false, "code": true, "thumbnail": true,
            "compression": "balanced", "precision": "exact" },
  "view": {}
}
```

* **`fractal.settings`** has the options of `quasivol bake --help-params`, as text. A value may be a number, a formula of
  `t`, `frame`, `time`, `start`, `end` and `fps`, or `keys(frame value mode, …)`.
* **`fractal.curves`** keeps the handles of the graph editor. Everything needed to bake is in `settings`.
* **`scene`** is what is rendered. Z is up, angles are in degrees, colors are linear. The fractal is the volume with the id `fractal`.
* **`scene.timeline`** has `start`, `end`, `step`, `current` and `fps`, which may be a number like 23.976. `playback` (`loop`, `once`,
  `bounce`), `speed` and `display` (`frames`, `seconds`, `timecode`) only change how the window plays and counts.
* **A formula of your own** is in `fractal.kernelSource`, as text, so it travels with the project unless `pack.code` is off. `fractal.kernelRev` has its name and a check number of its text, to notice changes.
* **The mesh of Fractalize** is `fractal.settings.mesh`. `fractal.mesh` says which file and object it was made from.
* **The inputs of a formula** are settings that begin with `in_`, such as `in_scale`.
* **Lightning** is `lightning`, `lightning_rate` and so on; the second effect has `lightning2`, `lightning2_rate`, up to `lightning12`. `lightning_frames` is a range such as
  `20-60`, `lightning_color` three numbers for red, green and blue. In baked files lightning is a grid of the same name, `lightning` or `lightning2`.
* **`merge_effects`** says whether drips and smoke become part of the `density` in a bake (the default), or grids named `drip`, `drip2`, `smoke`. A `density` with such effects has their names in its
  metadata, as `quasivol_merged`, and the box without them, as `quasivol_own_min` and `quasivol_own_max`. `fractal.baked.merged` notes the settings they were baked with.
* **Drip and smoke** work the same way: `drip`, `drip_size`, `drip2`, `smoke`, `smoke_amount` and so on. `drip_axis` is `-z`, `+z`, `-x`, `+x`, `-y` or `+y`.
* **Painted weights** are in `fractal.weights`: a list of groups with `name`, `lo` (the lowest corner), `cell` (the distance between two values), `n` (how many along X, Y and Z) and
  `layers`, one text for each X. A layer is base64 of runs: a byte below 64 stands for that many zeros and one more, 64 to 127 with the next byte for up to 16384 zeros, and 128 or
  more for that many values minus 127, which follow as bytes from 0 to 255. `drip_weights`, `lightning_weights` and `smoke_weights` name the group an effect uses, `relief_weights`
  the group where Fractalize puts its relief and holes.
* **`fractal.baked`** says which files the last bake made, and from which settings. With `own` they are volumes that the person chose: they are shown whatever the settings are,
  and `count` and `grids` say what is in them.
* **`fractal.packFrames`** is *Pack each frame, then delete it*: a bake puts its frames into this file one by one.
* **`fractal.kept`** has the values of settings whose checkbox is off, so that they come back.
* **`fractal.mesh_export`** has the settings of *Export as a mesh*.
* **Paths** are written relative to the project. `packed:NAME` is a file inside the archive. `####` stands for the frame number.
* **Missing values** get their defaults, and **unknown ones** are ignored. So a short file made by a script is fine.
* **`format`** goes up only when older versions could not read a file properly.

## Packing

`pack` says what a save puts into the file: `volumes` and `sequences` (animated volumes), `mesh` and `meshFrames` (animated meshes), `images`, `code`, and
`thumbnail`. Projects of versions before 0.1.35 have only `volumes`, which then stands for everything large.

| Compression | |
| --- | --- |
| none, fast, balanced, smallest | how hard zlib works. The volumes are the same in all of them |

| Precision | Each value |
| --- | --- |
| exact | stays as it is |
| high | is rounded to 1/1000 of the grid's largest value |
| compact | is rounded to 1/250 of it |

Rounded values compress better. Rounding is lost detail: keep the original volumes if you may need them. Frames that are the
same are stored once.

`packedWith` at the top of `project.json` says with which `compression` and `precision` the packed files were written, such as
`{ "compression": "balanced", "precision": "exact" }`. When a project is saved again with the same ones, volumes that are already in it are copied
over as they are, without unpacking and packing them again; images need only the same compression. Projects without `packedWith` (0.1.42 and older)
are packed anew once.

```sh
quasivol project info FILE.quasi
quasivol project pack FILE.quasi PACKED.quasi --compression smallest --precision high
quasivol project pack FILE.quasi PACKED.quasi --only volumes,code      # also: sequences, mesh, meshFrames, images, thumbnail
quasivol project unpack PACKED.quasi FOLDER
```

## .qvmesh

An animated mesh in one file, little-endian. `quasivol mesh` makes them from Blender's files.

| | |
| --- | --- |
| `QVMESH1\n` | 8 bytes |
| frames per second | 64-bit float |
| number of frames, kind | two 32-bit whole numbers |
| for every frame | number of points and of triangles (32-bit); the points (three 32-bit floats each, Z up); the corners of the triangles (32-bit) |

Kind 1: the same points and triangles in every frame, and only the first frame has its corners. Kind 0: every frame has its own.
Kind 2: like 0, followed by a *guide*, a simpler mesh with the same points in every frame, which tells how the object moves:
number of points and triangles, the corners, and the points of every frame. A frame with 0 triangles has those of the frame before.

A UV map may follow at the end: `UVS1`, the number of triangles (32-bit), and for each of its corners two 32-bit floats.

## Other files

* **`.config`**: the settings of a bake plus the placement of a cube, as JSON. Blender, Maya and older tools write it;
  **File > Open** and **File > Read a cube** read it.
* **`.voltracer`**: projects of VolTracer, the renderer that became part of this program. **File > Open** reads them.
* **`QuasiVol session.json`**: next to rendered images. `quasivol render` carries on from it.
