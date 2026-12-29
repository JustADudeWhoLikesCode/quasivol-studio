# How QuasiVol Studio is built

One portable C++20 program, `quasivol`, does all the work. Its window is a web page (`ui/`) that the program
serves to this computer only. On a Mac a small Swift app wraps that page; elsewhere Edge, Chrome or Chromium shows it in a window of its own.

| Folder | What it holds |
| --- | --- |
| `engine/platform` | Files, memory, processes and file windows on macOS, Linux and Windows |
| `engine/bake` | Fractal → OpenVDB: formula, culling, writing, animations, zips |
| `engine/mesh` | Fractalize: reading meshes, their distance field, the flat fractals, the holes and the Mandelboxes. Also the way back: a surface from a volume |
| `engine/volume` | Reading OpenVDB files and zip archives |
| `engine/render` | Path tracer. `shaders/` is compiled twice: as Metal for the GPU and as C++ for the CPU |
| `engine/studio` | Project files, scene, web server, jobs |
| `kernels` | The formula in Python, Lean and C++ ([KERNELS.md](KERNELS.md)) |
| `ui` | The page: plain JavaScript modules, nothing to compile |
| `integrations` | Blender add-on and Maya script |
| `examples` | Built-in projects |
| `app`, `tools` | The Mac app, launchers and installers, packaging |
| `tests` | `run.py` checks everything from the outside, `ui.mjs` the page's code, `test_maya.py` the Maya script |

* **Bakes and final renders** run as separate `quasivol` processes, so stopping one can't harm the window.
* **Kernels** are child processes that only iterate the formula; the engine makes the volume from their answers. They end with the program that started them.
* **The Code page** (`ui/code.js`, `ui/editor.js`, `ui/highlight.js`) is a plain text field below colored text, without any library.
* **Fractalize** (`engine/mesh`) works in the mesh's starting pose. For every point of a moving frame it looks up the distance to the
  surface and the place it had at the start, so the pattern stays on the surface. `relief.cpp` calculates a flat fractal as a picture
  of distances in several sizes; it is laid on the mesh all around (as seen along the three axes, mirrored, and blended by the higher relief where the
  surface faces between two of them; the carpet is shown closer there, `ReliefPart::Tile`, so that it fills each tile), around a sphere, in many patches or by the UV map. A mesh with handles (`handlesOf`: from the Euler characteristic)
  can't be laid around a sphere and gets the first. The picture is read at a size of about a voxel, so finer details don't become noise. Painted
  weights scale the relief and limit the holes. The surface never moves farther than the height allows. Blender's formats are first turned into one `.qvmesh` file by `integrations/blender/read_mesh.py`.
* **Inputs** (`engine/bake/inputs.cpp`) reads the `input:` lines of a formula. Each becomes a setting `in_NAME` that is sent to the kernel with the others.
* **In-house effects** (`engine/bake/lightning.cpp`, `drip.cpp`, `smoke.cpp`) work out every flash, drop and puff from the seed, so any frame can be drawn alone. Keyframes are added up
  to the frame at which each one begins. `draw_effects.cpp` writes each effect as a grid of its own; the live view draws the same grids in memory. A coarse map of the distance to the
  surface (`Surroundings`) tells where drops leave, which way is out, and where a hidden bolt has to stay.
* **Effects on a fractal that moves** (`LastingShape` in `engine/bake/effects.cpp`): a way over the surface changes completely with the smallest change of that surface, so it isn't looked for
  in every frame. Up to 16 frames are laid over each other by their centres, the ways are found on what is filled half of the time, and each frame only lays them onto its own surface. The bake
  works this shape out from the settings, the live view from the baked files, and for a draft from tiny frames (`draft-whole`).
* **Merging** (`engine/bake/merge.cpp`): drips are drawn in the voxels of the volume, smoke in its own larger ones and mixed between them. Then the finished density is read again node by node,
  the blocks they touch are written anew, and all others are copied. The app reads the names of merged effects from the file and doesn't draw them a second time.
* **Estimates** (`engine/bake/analysis.cpp`) try a few frames at two sizes and the others at a tiny one, which gives every frame its share of the work. While baking, the finished frames correct it.
* **Work without the window** (`engine/studio/headless.cpp`): the app writes down the command, starts `quasivol headless` detached and closes. That program waits for it to end, runs the
  work, keeps its state in the data folder, and opens the app again. An app that is opened meanwhile follows the state instead.
* **Checks** (`ui/checks.js`) look at a bake, render or save before it starts. The size of a bake comes from the engine's own estimate.
* **Mandelboxes in a mesh** (`engine/mesh/mandelbox.cpp`): a closed body with only right angles can be cut into boxes. Its faces are the cuts, the winding number tells which
  cells are inside, and neighbours are joined to large boxes. Each is mapped to the cube that the Mandelbox of this scale fills exactly.
* **Volumes from a folder** (`ui/own_volumes.js`, `ui/volume_sets.js`) take the place of a bake: `isBaked()` in `ui/viewport.js` is then always true. The engine reads them like any other.
* **Painted weights** (`ui/paint.js`, `ui/weights.js`, `ui/solid.js`): the page draws the surface itself with WebGL and keeps the weights as a coarse grid in space, which the engine
  asks when it chooses where a drop, flash or puff begins.
* **Mesh export** (`engine/mesh/surface.cpp`, `engine/studio/mesh_export.cpp`) puts one point into every cell that the surface crosses (surface nets), smooths
  the mesh without shrinking it and leaves out triangles by their error. Its colors come from the renderer's own material nodes. An estimate builds samples of it.
* **Projects** are `.quasi` files ([FILE_FORMAT.md](FILE_FORMAT.md)): zip archives with a JSON project inside. `project.json` says how the volumes were packed
  (`packedWith`); a save with the same compression and precision copies their compressed bytes from the old file (`ZipWriter::addCopy`, `vt_zip_raw`) and checks them
  by the CRC of those bytes, instead of unpacking and packing them again.
* **The live view** renders in a thread of the server. Every change gets a number, and each picture says which change it shows,
  so an old picture never appears for a new scene.
* **Undo** (`ui/history.js`) compares the project before and after an edit and keeps only the differences, both ways. The server
  stores them compressed in the data folder, one file per project, up to a limit.
* **Settings** are one JSON file in the data folder. "Save defaults" writes to it; until then changes only live in memory.
  "New projects start with" is a list of differences from the built-in defaults.
* **Shortcuts** are one table (`ui/shortcuts.js`). Menus, help, settings, key handling and [SHORTCUTS.md](SHORTCUTS.md) all come from it.
* **Stopping**: jobs get an interrupt (on Windows an event with their process number), save where they are, and end with 130.

## Rules that the design keeps

* The program listens on `127.0.0.1` only, answers only with the key of this start, and checks `Host` and `Origin`.
* It never contacts another computer.
* Programs that come with a project (kernels) run only after the person has agreed, each version once.
* Files may be damaged or hostile: every size, index and number is checked when it is read, and `tests/run.py hostile` tries it.
* The same settings give the same file, whatever the number of threads. A stopped and resumed render equals an uninterrupted one.
