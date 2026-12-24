# The .quasi file

A project file, in the way a `.blend` file is one. It is a **ZIP archive**, so any ZIP program opens it.

| Entry | |
| --- | --- |
| `mimetype` | the first entry, not compressed: `application/vnd.quasivol.project` |
| `project.json` | everything that is set, as UTF-8 JSON |
| `thumbnail.png` | optional small picture |
| `volumes/…` | optional: the packed volumes, OpenVDB files |
| `images/…` | optional: the packed HDRI picture |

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
  "pack": { "volumes": false, "compression": "balanced", "precision": "exact" },
  "view": {}
}
```

* **`fractal.settings`** has the options of `quasivol bake --help-params`, as text. A value may be a number, a formula of
  `t`, `frame`, `time`, `start`, `end` and `fps`, or `keys(frame value mode, …)`.
* **`fractal.curves`** keeps the handles of the graph editor. Everything needed to bake is in `settings`.
* **`scene`** is what is rendered. Z is up, angles are in degrees, colors are linear. The fractal is the volume with the id `fractal`.
* **A formula of your own** is in `fractal.kernelSource`, as text, so it travels with the project.
* **Paths** are written relative to the project. `packed:NAME` is a file inside the archive. `####` stands for the frame number.
* **Missing values** get their defaults, and **unknown ones** are ignored. So a short file made by a script is fine.
* **`format`** goes up only when older versions could not read a file properly.

## Packing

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

```sh
quasivol project info FILE.quasi
quasivol project pack FILE.quasi PACKED.quasi --compression smallest --precision high
quasivol project unpack PACKED.quasi FOLDER
```

## Other files

* **`.config`**: the settings of a bake plus the placement of a cube, as JSON. Blender, Maya and older tools write it;
  **File > Open** and **File > Read a cube** read it.
* **`.voltracer`**: projects of VolTracer, the renderer that became part of this program. **File > Open** reads them.
* **`QuasiVol session.json`**: next to rendered images. `quasivol render` carries on from it.
